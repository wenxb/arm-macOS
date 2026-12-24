// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once

namespace sm8750dp {
class DpComboPhy;
class DpSm8750;
DpSm8750 &dpBoard();
DpComboPhy &dpBoardCombo();
int dpBoardOrientation();
const char *dpBoardMmcxDetail();
} // namespace sm8750dp
