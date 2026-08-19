# Deck schema

Two schemas exist. You write the deck spec, and `hermesdisp.py` compiles it into
the wire deck the panel receives. You never write the wire deck by hand, but
knowing the split explains most of the errors you will hit.

## Deck spec (what you write)

| Field | Type | Default | Notes |
|---|---|---|---|
| `deck` | string | `"deck"` | Short id, echoed in every event |
| `title` | string | — | Cosmetic, for your own bookkeeping |
| `timeout_s` | int | `0` | Seconds of inactivity before the idle clock returns. `0` pins the deck indefinitely |
| `wrap` | bool | `true` | Knob wraps from the last card to the first |
| `transition` | `"slide"` \| `"none"` | `"slide"` | Slide costs about 160 ms |
| `show` | bool | `true` | `false` stages the deck without displaying it |
| `cards` | array | — | 1-10 cards |

### Fields on every card

| Field | Type | Notes |
|---|---|---|
| `id` | string | Defaults to the array index |
| `type` | string | `metric`, `text`, `html`, `image_url`, `image` |
| `label` | string | Human-readable name, returned in events |
| `action` | string | Opaque token returned when the knob is pressed on this card |

### `metric`

| Field | Notes |
|---|---|
| `value` | The number. Scaled down automatically if it is too wide |
| `label` | Small uppercase line above the number |
| `unit` | Line below the number |
| `sub` | Small dim line at the bottom |
| `color` | Accent, `#RRGGBB`. Default `#4FA3FF` |
| `bg` | Background, `#RRGGBB`. Default `#000000` |

Note: the device fonts are ASCII-only, so write `degrees` rather than `°C`, and
`GBP` rather than `£`. If you need a symbol, use an `html` card.

### `text`

| Field | Notes |
|---|---|
| `title` | Accent-coloured, up to 2 wrapped lines |
| `body` | White, up to 5 wrapped lines |
| `color`, `bg` | As above |

### `html`

| Field | Notes |
|---|---|
| `html` | Body fragment. Wrapped in the base stylesheet unless it starts with `<html` |
| `style` | Extra CSS injected into `<head>` |

### `image_url`

| Field | Notes |
|---|---|
| `url` | Fetched at push time |
| `fit` | `cover` (default, crops) or `contain` (letterboxes on black) |

### `image`

| Field | Notes |
|---|---|
| `path` | Local file, scaled and converted |
| `sha256` | Reuse a blob already cached on the panel, skipping the upload entirely |
| `fit` | As `image_url` |

## Wire deck (what the panel receives)

Identical, except that `html`, `image_url` and `image`+`path` cards have all
collapsed into `{"type":"image","sha256":"<64 hex>"}`. The panel only understands
`image`, `metric` and `text`.

## Push sequence

1. `POST /deck` with the wire deck. The panel stages it and replies with
   `missing`: the SHA-256 digests it has never seen.
2. `POST /blob` once per missing digest, as a multipart upload with an
   `X-Blob-Sha` header. The panel hashes the stream itself and rejects a
   mismatch, so a truncated upload can never be displayed.
3. `POST /show` renders every card into PSRAM and displays card 0.

Because blobs are content-addressed, pushing the same deck twice uploads nothing
the second time, and a card that recurs across unrelated decks, such as a logo or
an unchanged thumbnail, survives between them. The panel caches up to 64 blobs in flash and evicts the
oldest.

## Limits

| Limit | Value | Set by |
|---|---|---|
| Cards per deck | 10 | PSRAM: each card is a 360x360x16bpp sprite, 259,200 bytes |
| Deck JSON | 16 KB | Firmware |
| One image blob | 256 KB | Firmware |
| Cached blobs | 64 | Firmware |

`GET /health` reports the live values under `limits`, along with free PSRAM and
filesystem use.
