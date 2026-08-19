# Writing cards in HTML

The card is a 360x360 headless-Chromium screenshot, so anything CSS can draw, the
card can draw. The constraint is the physical screen: at 1.46 inches across, most
of what CSS offers is wasted or illegible.

## The safe area

`.safe` is 272x236, centred on the 360x360 canvas. It is inscribed in the visible
circle rather than fitted inside it with margin: half its diagonal is
`hypot(136, 118)` = 180.06px against a radius of 180, so its corners sit on the
bezel edge with nothing to spare. The largest *square* that fits is 254x254;
`.safe` trades 18px of height for 18px of width to stay on the same circle.

So corner-anchored content is the first thing to get clipped. Keep backgrounds,
borders and rounded corners a few pixels inside `.safe` rather than flush to it,
and treat everything outside it as unavailable.

## Skeletons

**Headline card**

```html
<div class="safe">
  <div class="eyebrow">XDA</div>
  <div class="rule"></div>
  <div class="title">5 Proxmox settings I change on every install</div>
  <div class="body">Self-hosting</div>
</div>
```

**Article card with a thumbnail.** The headline auto-clamps to two lines once a
`.thumb` is present.

```html
<div class="safe">
  <img class="thumb" src="https://example.com/hero.jpg">
  <div class="eyebrow">XDA &middot; 1 of 5</div>
  <div class="title">I replaced my NAS with a mini PC</div>
</div>
```

**Hero number.** Prefer a `metric` card unless you need a symbol or colour the
device fonts cannot draw.

```html
<div class="safe">
  <div class="eyebrow">Living room</div>
  <div class="huge">21.4&deg;</div>
  <div class="unit">feels like 20.1&deg;</div>
</div>
```

**Small table**

```html
<div class="safe">
  <div class="eyebrow">Proxmox</div>
  <div class="row"><span class="dim">CPU</span><span>12%</span></div>
  <div class="row"><span class="dim">RAM</span><span>41.2 / 64 GB</span></div>
  <div class="row"><span class="dim">Disk</span><span>68%</span></div>
</div>
```

Four rows is the comfortable maximum. Five will clip.

**Now playing**

```html
<div class="safe">
  <img class="avatar" src="https://example.com/art.jpg">
  <div class="title two">Paranoid Android</div>
  <div class="body">Radiohead</div>
</div>
```

## Rules

1. 14px is the floor. Below that the text is unreadable at arm's length.
2. Use a dark background. `#000` is the default, and the panel sits in a dark
   plastic-and-acrylic shell, so anything lighter glares.
3. One accent colour per deck, `#4FA3FF` unless the content has its own.
4. No animation, since the card is captured as a single screenshot.
5. No scrollbars, no `position: fixed`, and no viewport units beyond what the
   base stylesheet already sets. The viewport is exactly 360x360.
6. Remote images must be publicly reachable from the machine running the push.
   They are fetched synchronously with a 5-second network-idle wait, and a slow
   CDN gives you a blank thumbnail rather than a retry.
7. Flat colour compresses well. A card of solid blocks lands around 15 KB. A
   full-bleed photograph will hit the 256 KB ceiling and get re-encoded as JPEG,
   which puts visible ringing around small white text.

## Checking your work

```bash
hermesdisp.py preview /tmp/deck.json --out /tmp/preview
```

writes each card as a PNG without touching the panel. Do this whenever you invent
a layout rather than reusing a skeleton above.
