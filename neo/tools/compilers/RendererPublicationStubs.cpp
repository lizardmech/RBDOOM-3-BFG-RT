// SPDX-License-Identifier: GPL-3.0-or-later
#include "precompiled.h"
#pragma hdrstop

#include "../../renderer/Image.h"
#include "../../renderer/clean/NativeAdmission.h"
#include "../../renderer/clean/NativeWriterEndpoint121.h"

// rbdmap reuses the native model and image readers without a joined renderer
// or any published mesh ownership or image selector subscribers.
idImage::CleanSelectorWrite::CleanSelectorWrite( idImage &owner )
    : image( owner ), exceptions( 0 ), outer( false )
{
}

idImage::CleanSelectorWrite::~CleanSelectorWrite() = default;

namespace renderer_clean {

thread_local int writerPoseGameEntity121 = -1;

void RecordWriterEndpoint121( const NativeWriterInbox121 *, WriterEndpoint121 ) noexcept
{
}

bool FileBinaryGeometryEnabled() noexcept
{
    return false;
}

std::shared_ptr<const native_frontend::GeometryRevision>
ProduceFileBinaryGeometry( const idRenderModel *, SourceKey ) noexcept
{
    return {};
}

} // namespace renderer_clean
