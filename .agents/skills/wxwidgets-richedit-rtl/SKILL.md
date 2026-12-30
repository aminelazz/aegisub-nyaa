---
name: wxwidgets-richedit-rtl
description: >-
  Use this skill when implementing, extending, debugging, or porting native
  Right-to-Left (RTL) and BiDi text editing in wxWidgets apps (especially
  Aegisub's SubsTextEditCtrl) using Win32 RichEdit 4.1 (wxTE_RICH2) behind a
  UTF-8 abstraction with a non-Windows wxStyledTextCtrl fallback, or when
  configuring Windows MSVC Meson builds and GitHub Actions portable releases
  for such a project.
---

# wxWidgets Native RichEdit 4.1 RTL/BiDi Edit Box Runbook

## 1. Architecture Choice (Approach 2)

Replace direct `wxStyledTextCtrl` inheritance with a decoupled editor class (`SubsTextEditCtrl`) that exposes a **strictly UTF-8 byte-offset public API** across platforms:

- **`__WXMSW__`:** `wxTextCtrl` with `wxTE_MULTILINE | wxTE_RICH2 | wxTE_NOHIDESEL` (Win32 RichEdit 4.1 / `msftedit.dll` / `RICHEDIT50W`).
- **Non-Windows (`#else`):** Keep the existing `wxStyledTextCtrl` implementation compiling and working with `// TODO` markers until native `GtkTextView` (Pango/FriBidi/HarfBuzz) and `NSTextView` (CoreText) backends are implemented.
- **Why not alternatives:**
  - `wxStyledTextCtrl::SetBidirectional` in wxWidgets is MSW-only (no-op on GTK/macOS), refuses `wxSTC_BIDIRECTIONAL_R2L` (L2R base direction only), and leaves Scintilla BiDi experimental.
  - `wxRichTextCtrl` is owner-drawn without Unicode BiDi layout or Arabic contextual shaping.

Reference implementation in `aegisub-nyaa-rtl`:
- `libaegisub/include/libaegisub/utf_offset_map.h`, `libaegisub/common/utf_offset_map.cpp`, `tests/tests/utf_offset_map.cpp`
- `src/subs_edit_ctrl.h`, `src/subs_edit_ctrl.cpp`
- `src/text_selection_controller.h`, `src/text_selection_controller.cpp`
- `src/subs_edit_box.h`, `src/subs_edit_box.cpp`, `src/dialog_translation.cpp`, `src/auto4_lua.cpp`

## 2. Implementation Sequence

1. **Build & test UTF-8 ↔ UTF-16 offset mapping first (before touching UI files):**
   - Place `agi::UtfOffsetMap` and `agi::DetectAssTextIsRtl` in `libaegisub` (so `gtest-main` links cleanly).
   - `UtfOffsetMap` caches `utf8_to_utf16_` and `utf16_to_utf8_` in one O(N) pass:
     - 4-byte UTF-8 chars map to 2 UTF-16 code units (surrogate pair); trailing low surrogate snaps back to the codepoint's UTF-8 start offset so characters are never split.
     - Mid-codepoint UTF-8 offsets snap to the codepoint's UTF-16 start offset.
     - Range helpers preserve reversed ranges (`start > end`).
     - Initialize vectors with `{0}` and guard `SetText` cache reuse with `!utf8_to_utf16_.empty() && utf8_text == text_`.
   - `DetectAssTextIsRtl` skips properly closed `{...}` override blocks (unclosed trailing `{` counts as plain text, matching VSFilter/ASS) and `\N`/`\n`/`\h`, returning `true` when the first strong directional char via ICU `u_charDirection` is `U_RIGHT_TO_LEFT` or `U_RIGHT_TO_LEFT_ARABIC`.
   - Verify with `gtest` on: empty/clamping/cache reuse, pure ASCII + ASS tags, mixed Arabic/Hebrew + ASS tags + trailing punctuation (`!؟`), 4-byte UTF-8 / UTF-16 surrogate pairs (`🎬🔥`), reversed ranges, and auto-RTL detection.
   - Note: With C++20 + `/utf-8`, use regular `"..."` string literals (not `u8"..."`, which is `const char8_t[]`).

2. **Decouple controllers & callers from `wxStyledTextCtrl*`:**
   - Emit portable custom events from `SubsTextEditCtrl`:
     - `EVT_SUBS_TEXT_CHANGED` (`event.GetInt() != 0` flags a new undo action boundary, replacing `wxSTC_STARTACTION`)
     - `EVT_SUBS_SELECTION_CHANGED` (replaces `wxEVT_STC_UPDATEUI`)
     - `EVT_SUBS_DIRECTION_CHANGED` (`event.GetInt()` holds `static_cast<int>(agi::TextDirection)`)
   - Switch `TextSelectionController` to hold `SubsTextEditCtrl*` and call UTF-8 getters/setters (`GetUtf8InsertionPoint`, `GetUtf8SelectionStart/End`, `SetUtf8InsertionPoint`, `SetUtf8Selection`).
   - Preserve active selection in `TextSelectionController::SetInsertionPoint(pos)` when `selection_start != selection_end && (pos == selection_start || pos == selection_end)` (callers like `DialogSpellChecker::SetWord` call `SetSelection` then `SetInsertionPoint`).
   - Replace `GetSTCFocus()` (e.g., `src/auto4_lua.cpp`) with `HasEditorFocus()` (`HasFocus()` on MSW, `GetSTCFocus()` on `#else`).
   - Make `SetShiftEnterNewline(bool allow)` a `.cpp` method so the `#else` branch also calls `CmdKeyAssign`/`CmdKeyClear` on `wxSTC_KEY_RETURN | wxSTC_KEYMOD_SHIFT`.
   - Avoid `BEGIN_EVENT_TABLE` with a hard-coded base class; use `Bind(...)` identically across both platform branches.

3. **Persist & expose Base Direction (`Auto` / `LTR` / `RTL`):**
   - Store `"Text Direction": "auto"` under `"Subtitle" -> "Edit Box"` in `default_config.json`.
   - Expose via toolbar `wxChoice`, context menu radio submenu, and native Windows `Ctrl+Right Shift` (RTL) / `Ctrl+Left Shift` (LTR) shortcuts.

## 3. Win32 RichEdit 4.1 (`__WXMSW__`) Rules & Pitfalls

- **Header isolation & `ERROR` macro clash:** Never include Windows SDK headers in `.h` files. In `subs_edit_ctrl.cpp` under `#ifdef __WXMSW__`, include `<wx/msw/wrapwin.h>`, `<richedit.h>`, `<richole.h>`, `<tom.h>` **before** `<libaegisub/ass/dialogue_parser.h>` and immediately `#undef ERROR` (`wingdi.h` defines `ERROR 0`, breaking `SyntaxStyle::ERROR`).
- **Window handle:** Use `static_cast<HWND>(GetHandle())`, **not** `GetHwnd()` (not a public member of `wxTextCtrl` subclasses).
- **`ITextDocument` linking:** Query `EM_GETOLEINTERFACE` -> `IRichEditOle*` -> `QueryInterface(__uuidof(ITextDocument), ...)`. Never reference `IID_ITextDocument` directly (can cause `LNK2001`).
- **BiDi & selection notifications:**
  - OR `ENM_SELCHANGE` into `EM_SETEVENTMASK` (wxWidgets only enables `ENM_CHANGE`) and handle `EN_SELCHANGE` in `MSWOnNotify`.
  - Send `EM_SETEDITSTYLE` with `SES_BIDI` and `EM_SETBIDIOPTIONS` with `BOM_UNICODEBIDI` / `BOE_UNICODEBIDI` so BiDi works even on LTR system locales.
- **Re-entrant `RichEditBatchGuard`:** Maintain a `batch_depth` counter on the control. Only when `batch_depth` transitions `0 -> 1` (and back `1 -> 0`):
  - Mask off `ENM_CHANGE | ENM_SELCHANGE` via `EM_SETEVENTMASK` (prevents `EM_SETCHARFORMAT` / `EM_EXSETSEL` from firing commits or recursion).
  - Save/restore `CHARRANGE` (`EM_EXGETSEL`/`EM_EXSETSEL`) and scroll position (`EM_GETSCROLLPOS`/`EM_SETSCROLLPOS`).
  - Wrap with `ITextDocument::Undo(tomSuspend/tomResume)` and `Freeze`/`Unfreeze`.
  - Keep `in_style_update` separate from event-suppression flags so `SetTextTo` can safely run `UpdateStyle()` inside an outer batch guard.
- **Syntax colors & red wavy spellcheck squiggles:**
  - Cache `CHARFORMAT2W` structs per `SyntaxStyle` slot. Leave `CFE_AUTOCOLOR` and `CFE_AUTOBACKCOLOR` cleared (`0`) so explicit dark-mode `crTextColor` / `crBackColor` always apply.
  - On Windows 10/11 SDK (`_RICHEDIT_VER >= 0x0800`), `CHARFORMAT2W` has a dedicated `BYTE bUnderlineColor`; use `CFU_UNDERLINEWAVE` + `bUnderlineColor = 6` (red in RichEdit's underline color table). Only fall back to `(CFU_UNDERLINEWAVE | (6 << 4))` when `_RICHEDIT_VER < 0x0800`.
  - Call `wxTextCtrl::SetFont(font)` inside the batch guard alongside `EM_SETCHARFORMAT(SCF_DEFAULT, ...)` so `GetCharHeight()` stays accurate for calltip placement.
- **Paragraph direction (`PARAFORMAT2`):**
  - Apply `PFM_RTLPARA | PFM_ALIGNMENT` (`PFE_RTLPARA` + `PFA_RIGHT` vs `0` + `PFA_LEFT`) plus `BOE_FORCERECALC` (`_RICHEDIT_VER >= 0x0800`) and `Refresh()`.
  - **Always re-apply `ApplyParagraphDirection(true)` after `ChangeValue(...)`** (`SetTextTo` / `ReplaceAllAndSync`), because `WM_SETTEXT` can reset `PARAFORMAT2` to LTR.
  - In `SetTextDirection`, update `text_direction = dir` **before** calling `OPT_SET(...)->SetString(...)` so the `OPT_SUB` listener does not double-apply.
- **Keyboard direction switching (`Ctrl+Left/Right Shift`):**
  - In `MSWHandleMessage`, track `pending_dir_switch` on `WM_KEYDOWN` using `MapVirtualKey((lParam >> 16) & 0xFF, MAPVK_VSC_TO_VK_EX)` to distinguish `VK_RSHIFT` vs `VK_LSHIFT`.
  - Reset `pending_dir_switch = None` on any non-modifier key, `WM_KILLFOCUS`, or mouse click so `Ctrl+Shift+Arrow` / `Ctrl+Shift+Z` never flip direction. Trigger only on `WM_KEYUP` of `VK_SHIFT` or `VK_CONTROL`.
- **Hit-testing, selection, paste & calltips:**
  - RichEdit 4.1 `EM_CHARFROMPOS` and `EM_POSFROMCHAR` take **`POINTL*`** (`lParam` for `EM_CHARFROMPOS`; `wParam` with `u16_pos` in `lParam` for `EM_POSFROMCHAR`), not packed `MAKELPARAM(x, y)`.
  - Normalize `CHARRANGE` order (`cpMin <= cpMax`) before `EM_EXSETSEL`.
  - Intercept `WM_PASTE` in `MSWHandleMessage` and route to custom `Paste()` so RTF formatting never sneaks in.
  - Render calltips in a borderless `wxPopupWindow` with `AcceptsFocus() const override { return false; }`, clamping to `wxDisplay::GetClientArea()` and hiding on `wxEVT_KILL_FOCUS`.
  - Suppress `wxTextCtrl`'s native context menu by swallowing `OnRightDown` (saving selection + hit position) and handling `OnContextMenu` without `event.Skip()`.
  - Consume bare `Enter` / `Ctrl+Enter` in `SubsTextEditCtrl::OnKeyDown` (`wxEVT_CHAR_HOOK`); `SubsEditBox`'s handler runs earlier (LIFO) so grid/line hotkeys still fire.

## 4. Windows Meson & GitHub Actions Release Gotchas

- **Ambiguous target:** Use `meson compile -C build ./aegisub:executable` (not `aegisub`, which collides with `./libaegisub\aegisub:static_library`).
- **Rust `scuisei` linking on Windows:** Include `'synchronization'` in Windows link libs in `subprojects/packagefiles/scuisei/meson.build` (fixes `LNK2019` for `WaitOnAddress`, `WakeByAddressSingle`, `WakeByAddressAll`).
- **Untagged git clones:** Guard `src/res/res.rc` with `#ifndef RESOURCE_BASE_VERSION` (`0, 0, 0`) to match `tools/version.sh` when `tools/version.ps1` finds no tags.
- **GitHub Actions `PATH` shadowing (`link.exe`):** Never write `C:\Program Files\Git\usr\bin` to `$env:GITHUB_PATH` — `GITHUB_PATH` **prepends**, so GNU coreutils `link.EXE` shadows MSVC `link.exe`. Instead, **append** it via `$env:GITHUB_ENV` after `ilammy/msvc-dev-cmd@v1`:
  ```powershell
  "PATH=$($env:PATH);C:\Program Files\Git\usr\bin" | Out-File -FilePath $env:GITHUB_ENV -Encoding utf8 -Append
  ```
  Verify `(Get-Command link.exe).Source` is not under `\Git\usr\bin\` before `meson setup`.
- **Stale PDB limit:** If MSVC reports `LNK1318: Unexpected PDB error; LIMIT (12)`, delete `build\aegisub.pdb` and relink.
- **CI tag collision:** On forks whose upstream `ci.yml` triggers on `v*` tags and deletes non-matching release assets, use numeric tags without a leading `v` (e.g., `3.4.1-rtl`) or adjust `ci.yml` triggers.
