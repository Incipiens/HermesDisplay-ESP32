#!/usr/bin/env python3
"""hermesdisp - push screens to a HermesDisplay panel.

Renders HTML or remote-image cards to 360x360 PNGs, uploads only the images the
panel does not already have cached, and tells it to show the result.

Usage:
    hermesdisp.py discover
    hermesdisp.py health [--host HOST]
    hermesdisp.py push deck.json [--host HOST]
    hermesdisp.py push - [--host HOST]
    hermesdisp.py listen [--host HOST] [--exec CMD] [--webhook URL]
    hermesdisp.py brightness 60 [--host HOST]
    hermesdisp.py clear [--host HOST]
    hermesdisp.py config --name "Desk" --tz "GMT0BST,M3.5.0/1,M10.5.0"
    hermesdisp.py preview deck.json --out ./preview

The host can also come from the HERMESDISPLAY_HOST environment variable.
"""

from __future__ import annotations

import argparse
import hashlib
import io
import json
import os
import subprocess
import sys
from pathlib import Path
from typing import Any

import requests

TEMPLATE_PATH = Path(__file__).parent / "templates" / "card.html"
SCREEN = 360
MAX_BLOB_BYTES = 262_144
DEFAULT_TIMEOUT = 20


def _wrap_html(fragment: str, extra_style: str = "") -> str:
    """Wrap a body fragment in the base stylesheet; pass full documents through."""
    if "<html" in fragment.lower():
        return fragment
    template = TEMPLATE_PATH.read_text(encoding="utf-8")
    if "<div" not in fragment and "<section" not in fragment:
        fragment = f'<div class="safe">{fragment}</div>'
    return template.replace("__CONTENT__", fragment).replace(
        "__EXTRA_STYLE__", f"<style>{extra_style}</style>" if extra_style else ""
    )


class Renderer:
    """headless Chromium, reused on every card in a deck."""

    def __init__(self) -> None:
        self._playwright = None
        self._browser = None
        self._page = None

    def _ensure(self):
        if self._page is not None:
            return self._page
        try:
            from playwright.sync_api import sync_playwright
        except ImportError as exc:
            raise SystemExit(
                "HTML cards need Playwright.\n"
                "  pip install playwright && playwright install chromium"
            ) from exc

        self._playwright = sync_playwright().start()
        self._browser = self._playwright.chromium.launch(args=["--no-sandbox"])
        self._page = self._browser.new_page(
            viewport={"width": SCREEN, "height": SCREEN}, device_scale_factor=1
        )
        return self._page

    def render(self, html: str, wait_ms: int = 250) -> bytes:
        page = self._ensure()
        page.set_content(html, wait_until="load")
        try:
            page.wait_for_load_state("networkidle", timeout=5000)
        except Exception:
            pass
        page.wait_for_timeout(wait_ms)
        return page.screenshot(type="png")

    def close(self) -> None:
        for closer in (self._browser, self._playwright):
            if closer is None:
                continue
            try:
                closer.close() if closer is self._browser else closer.stop()
            except Exception:
                pass
        self._playwright = self._browser = self._page = None


def _fit_image(data: bytes, mode: str = "cover") -> bytes:
    """Fit image bytes into a 360x360 PNG."""
    from PIL import Image

    source = Image.open(io.BytesIO(data)).convert("RGB")
    canvas = Image.new("RGB", (SCREEN, SCREEN), (0, 0, 0))

    if mode == "contain":
        source.thumbnail((SCREEN, SCREEN), Image.LANCZOS)
        canvas.paste(source, ((SCREEN - source.width) // 2, (SCREEN - source.height) // 2))
    else:
        scale = max(SCREEN / source.width, SCREEN / source.height)
        resized = source.resize(
            (max(1, round(source.width * scale)), max(1, round(source.height * scale))),
            Image.LANCZOS,
        )
        canvas.paste(resized, ((SCREEN - resized.width) // 2, (SCREEN - resized.height) // 2))

    out = io.BytesIO()
    canvas.save(out, format="PNG", optimize=True)
    return out.getvalue()


def _shrink(data: bytes) -> bytes:
    """Shrink an oversized PNG under the panel's per-blob ceiling."""
    if len(data) <= MAX_BLOB_BYTES:
        return data

    from PIL import Image

    image = Image.open(io.BytesIO(data)).convert("RGB")

    for colors in (256, 128, 64):
        out = io.BytesIO()
        image.convert("P", palette=Image.ADAPTIVE, colors=colors).save(
            out, format="PNG", optimize=True
        )
        if out.tell() <= MAX_BLOB_BYTES:
            return out.getvalue()

    for quality in (88, 78, 68, 55):
        out = io.BytesIO()
        image.save(out, format="JPEG", quality=quality, optimize=True)
        if out.tell() <= MAX_BLOB_BYTES:
            return out.getvalue()

    raise SystemExit("card image will not fit under 256 KB even as JPEG")


def compile_deck(spec: dict[str, Any], renderer: Renderer | None = None) -> tuple[dict[str, Any], dict[str, bytes]]:
    """Compile a deck spec into the wire deck plus its image blobs."""
    blobs: dict[str, bytes] = {}
    wire_cards: list[dict[str, Any]] = []
    owned_renderer = False

    for index, card in enumerate(spec.get("cards", [])):
        card_type = card.get("type", "text")
        wire: dict[str, Any] = {
            "id": str(card.get("id", index)),
            "type": card_type,
        }
        for passthrough in ("action", "label"):
            if card.get(passthrough):
                wire[passthrough] = card[passthrough]

        if card_type in ("metric", "text"):
            for key in ("label", "value", "unit", "sub", "title", "body", "color", "bg"):
                if card.get(key) is not None:
                    wire[key] = card[key]
            wire_cards.append(wire)
            continue

        if card_type == "html":
            if renderer is None:
                renderer = Renderer()
                owned_renderer = True
            data = renderer.render(_wrap_html(card.get("html", ""), card.get("style", "")))
        elif card_type == "image_url":
            response = requests.get(card["url"], timeout=DEFAULT_TIMEOUT)
            response.raise_for_status()
            data = _fit_image(response.content, card.get("fit", "cover"))
        elif card_type == "image":
            if card.get("sha256") and not card.get("path"):
                wire["sha256"] = card["sha256"]
                wire_cards.append(wire)
                continue
            data = _fit_image(Path(card["path"]).read_bytes(), card.get("fit", "cover"))
        else:
            raise SystemExit(f"card {wire['id']}: unknown type {card_type!r}")

        data = _shrink(data)
        digest = hashlib.sha256(data).hexdigest()
        blobs[digest] = data
        wire["type"] = "image"
        wire["sha256"] = digest
        wire_cards.append(wire)

    if owned_renderer and renderer is not None:
        renderer.close()

    wire_deck = {
        "deck": spec.get("deck", "deck"),
        "cards": wire_cards,
        "show": spec.get("show", True),
    }
    for key in ("title", "wrap", "transition", "timeout_s"):
        if spec.get(key) is not None:
            wire_deck[key] = spec[key]
    return wire_deck, blobs


class Panel:
    def __init__(self, host: str) -> None:
        if not host.startswith("http"):
            host = f"http://{host}"
        self.base = host.rstrip("/")

    def _post(self, path: str, **kwargs) -> dict[str, Any]:
        response = requests.post(f"{self.base}{path}", timeout=DEFAULT_TIMEOUT, **kwargs)
        try:
            payload = response.json()
        except ValueError:
            response.raise_for_status()
            return {}
        if not response.ok:
            raise SystemExit(f"panel error {response.status_code}: {payload.get('error', payload)}")
        return payload

    def health(self) -> dict[str, Any]:
        return requests.get(f"{self.base}/health", timeout=DEFAULT_TIMEOUT).json()

    def push(self, deck: dict[str, Any], blobs: dict[str, bytes], verbose: bool = True) -> dict:
        result = self._post("/deck", json=deck)
        missing = result.get("missing", [])
        if verbose:
            cached = len(blobs) - len(missing)
            print(f"staged {result.get('cards')} cards; "
                  f"{len(missing)} images to upload, {cached} already cached")

        for digest in missing:
            data = blobs.get(digest)
            if data is None:
                raise SystemExit(f"panel wants blob {digest[:12]} but it was not rendered")
            self._post(
                "/blob",
                headers={"X-Blob-Sha": digest},
                files={"file": (f"{digest}.png", data, "application/octet-stream")},
            )
            if verbose:
                print(f"  uploaded {digest[:12]} ({len(data) // 1024} KB)")

        if missing or not result.get("shown"):
            self._post("/show", json={})
        return result

    def brightness(self, value: int) -> dict:
        return self._post("/brightness", json={"value": value})

    def clear(self) -> dict:
        return self._post("/clear", json={})

    def config(self, **kwargs) -> dict:
        return self._post("/config", json={k: v for k, v in kwargs.items() if v is not None})


def discover(seconds: float = 4.0) -> list[dict[str, Any]]:
    try:
        from zeroconf import ServiceBrowser, ServiceListener, Zeroconf
    except ImportError as exc:
        raise SystemExit("discovery needs zeroconf: pip install zeroconf") from exc

    import socket
    import time

    found: list[dict[str, Any]] = []

    class Listener(ServiceListener):
        def add_service(self, zc, type_, name):
            info = zc.get_service_info(type_, name, timeout=3000)
            if info is None:
                return
            addresses = [socket.inet_ntoa(a) for a in info.addresses if len(a) == 4]
            props = {k.decode(): v.decode() for k, v in info.properties.items()
                     if k and v is not None}
            found.append({"name": name, "addresses": addresses,
                          "port": info.port, "properties": props})

        def update_service(self, zc, type_, name):
            pass

        def remove_service(self, zc, type_, name):
            pass

    zc = Zeroconf()
    ServiceBrowser(zc, "_hermesdisplay._tcp.local.", Listener())
    time.sleep(seconds)
    zc.close()
    return found


def resolve_host(explicit: str | None) -> str:
    if explicit:
        return explicit
    env = os.environ.get("HERMESDISPLAY_HOST")
    if env:
        return env
    panels = discover()
    if not panels:
        raise SystemExit(
            "no panel found. Pass --host <ip>, or set HERMESDISPLAY_HOST."
        )
    address = panels[0]["addresses"][0]
    print(f"using discovered panel at {address}", file=sys.stderr)
    return address


def listen(host: str, exec_cmd: str | None, webhook: str | None) -> None:
    try:
        import websocket
    except ImportError as exc:
        raise SystemExit("listen needs websocket-client: pip install websocket-client") from exc

    url = f"ws://{host.replace('http://', '').split(':')[0]}:81/"
    print(f"listening on {url}", file=sys.stderr)

    def on_message(_ws, message):
        print(message, flush=True)
        try:
            event = json.loads(message)
        except ValueError:
            return
        if webhook:
            try:
                requests.post(webhook, json=event, timeout=10)
            except requests.RequestException as exc:
                print(f"webhook failed: {exc}", file=sys.stderr)
        if exec_cmd:
            env = dict(os.environ)
            for key, value in event.items():
                env[f"HD_{key.upper()}"] = str(value)
            subprocess.run(exec_cmd, shell=True, input=message,
                           text=True, env=env, check=False)

    ws = websocket.WebSocketApp(url, on_message=on_message)
    ws.run_forever(reconnect=5)


def load_spec(source: str) -> dict[str, Any]:
    raw = sys.stdin.read() if source == "-" else Path(source).read_text(encoding="utf-8")
    return json.loads(raw)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--host", help="panel IP or hostname")
    sub = parser.add_subparsers(dest="command", required=True)

    sub.add_parser("discover")
    sub.add_parser("health")
    sub.add_parser("clear")

    push = sub.add_parser("push")
    push.add_argument("spec", help="deck spec JSON file, or - for stdin")

    preview = sub.add_parser("preview")
    preview.add_argument("spec")
    preview.add_argument("--out", default="./preview")

    bright = sub.add_parser("brightness")
    bright.add_argument("value", type=int)

    conf = sub.add_parser("config")
    conf.add_argument("--name")
    conf.add_argument("--tz")

    listen_cmd = sub.add_parser("listen")
    listen_cmd.add_argument("--exec", dest="exec_cmd")
    listen_cmd.add_argument("--webhook")

    args = parser.parse_args()

    if args.command == "discover":
        panels = discover()
        if not panels:
            print("no panels found")
            return
        for panel in panels:
            props = panel["properties"]
            print(f"{props.get('name', panel['name'])}  "
                  f"{panel['addresses'][0]}:{panel['port']}  "
                  f"id={props.get('id')} fw={props.get('fw')}")
        return

    if args.command == "preview":
        spec = load_spec(args.spec)
        _, blobs = compile_deck(spec)
        out_dir = Path(args.out)
        out_dir.mkdir(parents=True, exist_ok=True)
        for digest, data in blobs.items():
            (out_dir / f"{digest[:12]}.png").write_bytes(data)
        print(f"wrote {len(blobs)} card images to {out_dir}")
        return

    panel = Panel(resolve_host(args.host))

    if args.command == "health":
        print(json.dumps(panel.health(), indent=2))
    elif args.command == "push":
        deck, blobs = compile_deck(load_spec(args.spec))
        panel.push(deck, blobs)
        print("shown")
    elif args.command == "brightness":
        print(json.dumps(panel.brightness(args.value)))
    elif args.command == "clear":
        print(json.dumps(panel.clear()))
    elif args.command == "config":
        print(json.dumps(panel.config(name=args.name, tz=args.tz)))
    elif args.command == "listen":
        listen(panel.base, args.exec_cmd, args.webhook)


if __name__ == "__main__":
    main()
