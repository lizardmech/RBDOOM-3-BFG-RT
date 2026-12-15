// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
class idRenderWorldLocal;
struct renderView_s;
namespace level_census {
#if defined(DMAP)
inline void Begin(const char *) {}
inline void Ready() {}
inline void Observe(idRenderWorldLocal *, const renderView_s &) {}
inline void Event(const char *) {}
inline void Frame() {}
#else
void Begin(const char *map);
void Ready();
void Observe(idRenderWorldLocal *, const renderView_s &);
void Event(const char *kind);
void Frame();
#endif
} // namespace level_census
