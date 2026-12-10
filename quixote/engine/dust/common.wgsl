// SPDX-License-Identifier: GPL-2.0-or-later
const LOG2_10 = 3.32192809488736235;
const LOG10_2 = 0.30102999566398120;
fn reflect101(i: i32, n: i32) -> i32 {
  if (n <= 1) { return 0; }
  var j = i;
  loop {
    if (j < 0) { j = -j; } else if (j >= n) { j = 2 * n - 2 - j; } else { break; }
  }
  return j;
}
