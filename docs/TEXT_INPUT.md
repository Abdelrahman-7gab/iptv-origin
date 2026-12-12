# Text input: how fields take typing on each platform

Every text field (server address, user name, password, PIN, IPTV provider details, Search, a profile's name) goes
through the same three calls in `src/platform/plat.h`:

- `plat_text_begin(cur, secret)`: the field wants the system keyboard. `cur` is what it holds now.
- `plat_text_end()`: typing is over.
- `plat_text_tick()`: called every frame; delivers what was typed.

Fields receive typing in one shape on every platform: `app_text("\b")` for one character off the end, and
`app_text("…")` for text added at the end. No screen knows which keyboard typed.

## LG webOS and the Mac

Unchanged: `plat_text_begin` is `SDL_StartTextInput`, `plat_text_end` is `SDL_StopTextInput`. On LG the app's own
on-screen keyboard (`src/ui/osk.c`) is the default; its keyboard key hands over to the webOS keyboard through these
calls. The Magic Remote and the webOS keyboard work as before.

## Android TV: a real Android text box

### The problem

SDL2's Android text input (`SDLInputConnection` in `SDLActivity.java`) keeps its own copy of the text, which starts
empty, not as the field's text. On every change from the keyboard it compares the two and replays the difference as
made-up key presses (`nativeGenerateScancodeForUnichar`) plus text. That gave the bugs seen on a Mi Box with Gboard:

- The made-up key presses also reach the app's remote-key handling, so a key could act as a remote key (a stray ":").
- Its Backspaces are applied at the app's own cursor, not at the keyboard's, so an older character changed.
- Gboard's composing text (`setComposingText`, `setComposingRegion`, tapping another word) drifts out of step with
  SDL's copy. SDL's tracker has a run of fixes for this: backspace on API 30+, a backspace arriving after composed text,
  "use real editable text and mimic the edit operations".
- Before 0.4.5 the app never asked for text input on Android at all, so the Google TV / Google Home phone remote had no
  active field to type into (`requestCursorAnchorInfo on inactive InputConnection`).

### The approach

This is the full-editing-state model Flutter's Android text input uses (`TextInputPlugin` / `InputConnectionAdaptor`):
the platform owns a real editable text and sends the whole state, never individual keys.

1. `plat_text_begin` calls `MainActivity.textBegin(text, secret)`. That puts an invisible 1×1 Android `EditText` in the
   window, sets it to the field's current text with the cursor at the end, focuses it and shows the keyboard. Gboard,
   the phone remote's keyboard, voice typing, paste, and a USB or Bluetooth keyboard all edit a real Android field, the
   same as in any Android app.
2. A `TextWatcher` sends the box's whole text to the app on every change (`nativeTextBox(text, 0)`).
3. `plat_text_tick` compares it with the last text the field was given: it keeps the common start, sends one `"\b"`
   per code point after it, then appends the new remainder. Since the field and the box start from the same text, the
   field always ends up identical to the box, whatever Gboard did in between (composing, corrections, moving the
   cursor, paste).
4. Done/Enter on the keyboard (`IME_ACTION_DONE`) acts as OK on the field (`nativeTextBox(null, 1)`). Back with the
   keyboard already hidden leaves the field (`nativeTextBox(null, 2)`, sent to the app as Down, which ends typing on
   every screen).
5. `plat_text_end` hides the keyboard and gives focus back to SDL's surface.

The app's own on-screen keyboard is not used on Android: text fields open Gboard (`plat_text_input()` returns 1).
Passwords use `TYPE_TEXT_VARIATION_PASSWORD`, and suggestions and auto-correct are off for all fields (`TYPE_TEXT_FLAG_NO_SUGGESTIONS`).

### Limits

- The app's field always edits at its end. Any edit in the middle is sent as Backspaces back to that point, then the
  new text; the result is right, but a long field edited near its start re-sends its tail.
- A field holds at most 1023 bytes through this route.
