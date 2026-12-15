// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
class idRenderWorld;
class idBounds;
// Copy the current bounds value, never a renderer parameter address. A failed
// lookup leaves output unchanged and retains the original lookup diagnostics.
// Unknown world implementations keep their existing public lookup behavior.
bool R_CopyRenderEntityBounds( const idRenderWorld* world, int handle, idBounds& output );
