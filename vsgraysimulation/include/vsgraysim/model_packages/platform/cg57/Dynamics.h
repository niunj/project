#pragma once
#include "../surface_vessel/Dynamics.h"

namespace vsgraysim::stations {
// Estimated response for a large surface vessel. No sea-trial calibration.
class CG57 final : public SurfaceVessel {
public:
    // NHHC DANFS CG-57 records a 30 kn passage. Conservative service
    // reference only. Neither the maximum speed nor RPM is a trial result.
    static constexpr double referenceMps=30.*1852./3600.;
    CG57():SurfaceVessel("cg57/v3",{150,-60,55,95,5.5,2.5,.28,1.55,15,5,.8},referenceMps){}
};
}
