# Keyboard compatibility

Notes for future work, written down while getting the first keyboard
working.

## The problem

BLE keyboards do not agree on an input report layout. Each one declares
its own in a Report Map (report descriptor), and general-purpose systems
like macOS parse that descriptor in full, which is how they work with
any keyboard you plug in.

trimac does not parse it. It recognises the two layouts seen on real
hardware:

| Layout | Handled |
|---|---|
| 8 bytes, boot format (modifiers, reserved, key x6) | yes |
| 7 bytes (modifiers, key x6 - no reserved byte; MX Keys sends this) | yes |
| NKRO bitmaps and anything else | logged raw, not decoded |

All of that variation is absorbed in one place, `normalize_report()` in
`input_keyboard.c`. Everything downstream - router, keymap, the output
side - only ever sees the internal `keyboard_state`. Keep it that way
when adding layouts.

## How to support arbitrary keyboards

A fallback chain, cheapest first:

```text
1. known layout (8 or 7 bytes)  -> current normalize_report()
2. Report Map parsed            -> extract per the parsed plan
3. parse failed / unknown       -> force Boot Protocol
4. still nothing                -> log raw and report as unsupported
```

### Forcing Boot Protocol (cheap insurance, half a day)

Write the HOGP protocol mode after connecting (`bt_hogp_pm_write()`) and
a compliant keyboard switches to the fixed 8-byte boot layout, erasing
the differences entirely.

Limits: keyboards without a boot report characteristic ignore it, and
consumer reports (volume keys and such) are lost - out of scope here
anyway.

### Parsing the Report Map (the real fix, a few days)

Read the descriptor once per connection with `bt_hogp_map_read()` and
build a per-report extraction plan:

```c
struct report_plan {
    uint8_t report_id;
    uint16_t modifier_bit_offset;   /* where the 8 modifier bits sit */
    enum { KEYS_ARRAY, KEYS_BITMAP } key_type;
    uint16_t key_bit_offset;
    uint8_t  key_count;             /* ARRAY: number of key slots */
    uint8_t  usage_min;             /* BITMAP: usage ID of bit 0 */
};
```

Only a fraction of the descriptor matters: Usage Page, usage ranges,
Report ID, Report Size, Report Count, and whether the Input item is an
array or a bitmap. Mouse, consumer and vendor pages get skipped.

At runtime the plan drives extraction into `keyboard_state`; a bitmap
keyboard resolves as "bit position + usage_min". The parser is a pure
function, so real descriptors can be dumped from hardware and replayed
as unit tests on the host - new keyboards can then be supported without
having the hardware in hand.

## Things that are true and easy to get wrong

**Passkey digits never arrive as HID reports.** During pairing the six
digits are consumed by the keyboard's SMP implementation directly, not
sent as keystrokes (otherwise sniffing the pairing would defeat it).
Deducing a report layout from what gets typed during pairing is
therefore impossible - and input report subscription only happens after
encryption anyway.

**Guessing the layout from live data has a hard limit.** Report length
is known as soon as reports arrive (that is what the 8/7-byte check
uses), but what the bits *mean* cannot be derived from the data alone.
Doing it properly would require a calibration step - "press the key next
to Shift" - which is a poor experience. Reading the Report Map removes
the guessing entirely.

**macOS's keyboard setup assistant is about layout, not format.** When a
Mac pairs a keyboard it may ask you to press the key next to Shift. That
identifies the *physical layout* (ANSI/ISO/JIS) from the usage ID it
receives (ISO sends 0x64, JIS 0x87), not the report format. It is
exactly the calibration approach above, narrowed to the one question
data cannot answer.

For trimac:

- the input side is unaffected: usage IDs are forwarded as-is and the
  Mac interprets them
- the assistant may appear on a Mac when it pairs with trimac; just
  follow it on the input keyboard
- each Mac sees a single keyboard, so it asks once. Swapping the
  physical keyboard behind trimac does not disturb the host's setting -
  a quiet benefit of routing
