// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
class idRenderWorldLocal;
struct renderView_s;
namespace native_capture_diagnostic {
void Begin(const char *map);
void Ready();
void BeforeJoinedFrame();
void AfterJoinedFrame();
void ObserveView(idRenderWorldLocal &, const renderView_s *);
bool NeedsCleanup();
void JoinedCleanup();
void MapUnloading();
void Frame();
} // namespace native_capture_diagnostic
