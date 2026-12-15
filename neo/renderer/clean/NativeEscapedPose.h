// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "NativeAdmission.h"

class idAnimator;
class idEntity;
class idJointMat;

namespace renderer_clean {
// Available only while retained capture owns a matching serial transaction.
bool CanStageEscapedPose(const idRenderEntityLocal &, RootStamp, InstanceHandle,
    SourceKey, const idEntity &, int spawn, idAnimator &);
AdmissionError StageEscapedPose(const idRenderEntityLocal *, RootStamp, InstanceHandle,
    SourceKey, const idEntity *, int spawn, idAnimator *, const idJointMat *&input);
}
