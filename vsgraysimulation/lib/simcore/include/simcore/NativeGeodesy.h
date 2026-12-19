#pragma once
#include <vsgraysim/spatial/Geodesy.h>
namespace simcore::geo::nativegeo {
using vsgraysim::spatial::deg2rad;
using vsgraysim::spatial::geodeticToECEF;
using vsgraysim::spatial::geoEast;
using vsgraysim::spatial::geoUp;
using vsgraysim::spatial::makeEnuToWorldMatrix;
using vsgraysim::spatial::localToECEF;
using vsgraysim::spatial::ecefToLocal;
using vsgraysim::spatial::ecefToGeodetic;
using vsgraysim::spatial::rayIntersectEllipsoid;
}
