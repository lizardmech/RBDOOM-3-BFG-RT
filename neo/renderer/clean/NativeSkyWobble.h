// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

namespace renderer_clean {
// Match the native sky texgen. Both retained and compiled worlds provide
// validated stage registers. Speed and rotation are revolutions per minute.
inline void EvaluateWobbleAxes(const float *regs, const int *p, float seconds, idVec3 (&wobble)[3]) {
    const float degrees=regs[p[0]]*(idMath::PI/180.f);
    const float speed=regs[p[1]]*(2.f*idMath::PI/60.f),rotation=regs[p[2]]*(2.f*idMath::PI/60.f);
    float s,c,ws,wc,rs,rc;idMath::SinCos(speed*seconds,s,c);idMath::SinCos(degrees,ws,wc);
    idVec3 axis[3];axis[2].Set(ws*c,ws*s,wc);
    axis[1][0]=-s*s*ws;axis[1][2]=-s*ws*ws;axis[1][1]=idMath::Sqrt(idMath::Fabs(1.f-axis[1][0]*axis[1][0]-axis[1][2]*axis[1][2]));
    axis[1]-=(axis[2]*axis[1])*axis[2];axis[1].Normalize();axis[0].Cross(axis[1],axis[2]);
    idMath::SinCos(rotation*seconds,rs,rc);wobble[0]=axis[0]*rc+axis[1]*rs;wobble[1]=axis[1]*rc-axis[0]*rs;wobble[2]=axis[2];
}
} // namespace renderer_clean
