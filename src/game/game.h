#pragma once

#include "../engine/core/core.h"

// Game initialization and shutdown
bool game_init(Engine* engine, const char* asset_path);
void game_shutdown(void);

// Per-frame update (called by engine)
void game_update(f64 dt);

// Per-frame render (called by engine)
void game_render(f64 dt);