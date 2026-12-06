#pragma once
#include <cstdint>

// Game settings in settings.toml, beside the executable. The SDK loads that file.
// A bool or uint32 is a field here and one entry in app::kGame.options.
// A float, string, or table is read in Load and written in Save.

namespace game {

struct Options {};

Options& Opt();
void Load(const void* table);
void Save(void* table);
// After the SDK load. Writes settings.toml beside the exe when that file is missing.
void WriteDefaults();

}  // namespace game
