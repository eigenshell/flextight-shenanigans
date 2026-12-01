/* SPDX-License-Identifier: GPL-2.0-or-later */
/* qx_keymap: the review's keyboard presets (qwerty, dvorak; the user
 * types both): which typed character does what, the hint beside each
 * control, and the keymap dialog's rows. Matched on the typed character
 * (a key's shifted symbol beside it); the same physical block in every
 * preset. The page reads it once and looks keys up itself, at once (a
 * key's default is stopped while its event is handled). */
#ifndef QX_KEYMAP_H
#define QX_KEYMAP_H

/* Every preset -> a new JSON text (malloc'd: free it; NULL when memory
 * ran out):
 * {"presets": [names, the first the default],
 *  "keys": {preset: {key: action}} (its own keys and the common ones:
 *   arrows, Enter, x, Backspace, 0, Escape, ? and /; key as the page's
 *   KeyboardEvent.key, lower-cased),
 *  "ctrl": {preset: {key: action}} (with Ctrl held; "Z": Ctrl+Shift+Z),
 *  "hint": {preset: {action: its first key as the control shows it}},
 *  "rows": {preset: [[[keys as the dialog shows them], what it does]...]}
 *   (in the dialog's order, actions without a key left out)} */
char* qx_keymap_json(void);

#endif
