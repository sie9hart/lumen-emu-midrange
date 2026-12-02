// SPDX-FileCopyrightText: Copyright 2026 PS4 Mid-range contributors
// SPDX-License-Identifier: GPL-2.0-only

#pragma once

#include "common/types.h"

namespace Core::Loader {
class SymbolsResolver;
}

namespace Libraries::Ult {
void RegisterLib(Core::Loader::SymbolsResolver* sym);
} // namespace Libraries::Ult
