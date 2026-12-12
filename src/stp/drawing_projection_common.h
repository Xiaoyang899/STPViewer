#pragma once
#include "drawing.h"
#include <gp_Ax2.hxx>
#include <stdexcept>

namespace Stp::Projection {
inline const std::array<gp_Ax2,4>& frames()
{
    static const gp_Pnt origin(0,0,0);
    static const std::array<gp_Ax2,4> value{{
        gp_Ax2(origin,gp::DZ(),gp::DX()),
        gp_Ax2(origin,gp_Dir(1,-1,1),gp_Dir(1,1,0)),
        gp_Ax2(origin,gp_Dir(0,-1,0),gp::DX()),
        gp_Ax2(origin,gp::DX(),gp::DY())
    }};
    return value;
}
inline void checkCancel(const std::atomic_bool& cancel)
{
    if (cancel.load()) throw std::runtime_error("操作已取消");
}
void normalize(DrawingView&, double extent, const std::atomic_bool& cancel);
}
