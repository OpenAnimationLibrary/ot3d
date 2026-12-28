

#include "toonz/tstageobjectspline.h"
#include "ammodel.h"
#include "tconst.h"
#include "tstroke.h"
#include "tstream.h"
#include "tconvert.h"
#include "tdoubleparam.h"
#include "tdoublekeyframe.h"

#include <QDebug>
#include <cmath>
#include <memory>

//=============================================================================

PERSIST_IDENTIFIER(TStageObjectSpline, "pegbarspline")

DEFINE_CLASS_CODE(TStageObjectSpline, 19)

namespace {
int idBaseCode = 1;
}

//=============================================================================
//
// PosPathKeyframesUpdater
//
// When the spline changes its shape, the PosPathKeyframesUpdater update the
// PosPath channel keyframes.
// If an object is close to a spline control point it must remain close to it
// If the object is between two control points, then the ratio of the distances
// along the spline to the two control points remain the same.
//-----------------------------------------------------------------------------

class PosPathKeyframesUpdater {
  std::vector<double> m_oldControlPointsLengths;
  std::vector<double> m_newControlPointsLengths;
  double m_oldSplineLength, m_newSplineLength;

public:
  PosPathKeyframesUpdater(TStroke *oldSpline, TStroke *newSpline)
      : m_oldSplineLength(0), m_newSplineLength(0) {
    assert(oldSpline);
    assert(newSpline);
    m_oldSplineLength = oldSpline->getLength();
    m_newSplineLength = newSpline->getLength();
    int m;
    m = oldSpline->getControlPointCount();
    for (int i = 0; i < m; i += 4)
      m_oldControlPointsLengths.push_back(
          oldSpline->getLengthAtControlPoint(i));
    m = newSpline->getControlPointCount();
    for (int i = 0; i < m; i += 4)
      m_newControlPointsLengths.push_back(
          newSpline->getLengthAtControlPoint(i));
  }

  void update(TDoubleParam *param) {
    assert(m_newSplineLength > 0);
    if (m_newSplineLength <= 0) return;
    for (int j = 0; j < param->getKeyframeCount(); j++) {
      TDoubleKeyframe kf = param->getKeyframe(j);
      double s           = m_oldSplineLength * kf.m_value * 0.01;
      update(s);
      double updatedValue = s * 100.0 / m_newSplineLength;
      kf.m_value          = updatedValue;
      param->setKeyframe(j, kf);
    }
  }
  void update(double &s);
};

//-----------------------------------------------------------------------------

void PosPathKeyframesUpdater::update(double &s) {
  int k    = 0;
  int oldm = (int)m_oldControlPointsLengths.size();
  int newm = (int)m_newControlPointsLengths.size();
  while (k < oldm && m_oldControlPointsLengths[k] <= s) k++;
  if (k >= oldm) {
    // all CP lengths <=s
    if (oldm - 1 < newm)
      s = m_newControlPointsLengths[oldm - 1];
    else
      s = m_newSplineLength;
  } else if (k == 0) {
    // all CP lengths >s
    s = 0;
  } else {
    if (k >= newm)
      s = m_newSplineLength;
    else {
      double sa    = m_oldControlPointsLengths[k - 1];
      double sb    = m_oldControlPointsLengths[k];
      double newSa = m_newControlPointsLengths[k - 1];
      double newSb = m_newControlPointsLengths[k];
      assert(sa <= s && s < sb);
      if (sa >= sb) {
        s = (newSa + newSb) * 0.5;
      } else {
        s = newSa + (newSb - newSa) * (s - sa) / (sb - sa);
      }
    }
  }
}

//=============================================================================
// TStageObjectSpline

TStageObjectSpline::TStageObjectSpline()
    : TSmartObject(m_classCode)
    , m_stroke(0)
    , m_dagNodePos(TConst::nowhere)
    , m_id(-1)
    , m_idBase(std::to_string(idBaseCode++))
    , m_name("")
    , m_active(false)             // Needed for T2D compatibility
    , m_color(0)                  // Needed for T2D compatibility
    , m_steps(10)                 // Needed for T2D compatibility
    , m_width(1)                  // Needed for T2D compatibility
    , m_externalDataFound(false)  // Needed for T2D compatibility
    , m_isOpened(false) {
  double d = 30;
  std::vector<TThickPoint> points;
  points.push_back(TPointD(0, 0));
  points.push_back(TPointD(d, 0));
  points.push_back(TPointD(2.0 * d, 0));
  m_stroke = new TStroke(points);
}

//-----------------------------------------------------------------------------

TStageObjectSpline::~TStageObjectSpline() {
  delete m_stroke;
  for (int i = 0; i < (int)m_posPathParams.size(); i++)
    m_posPathParams[i]->release();
  m_posPathParams.clear();
}

//-----------------------------------------------------------------------------

TStageObjectSpline *TStageObjectSpline::clone() const {
  TStageObjectSpline *clonedSpline = new TStageObjectSpline();
  clonedSpline->m_id               = m_id;
  clonedSpline->m_name             = m_name;
  clonedSpline->setStroke(new TStroke(*m_stroke));
  clonedSpline->setPlane(m_plane.rotationX, m_plane.rotationY, m_plane.zOffset);
  clonedSpline->m_interpolationStroke =
      m_interpolationStroke;          // Needed for T2D compatibility
  clonedSpline->m_color  = m_color;   // Needed for T2D compatibility
  clonedSpline->m_active = m_active;  // Needed for T2D compatibility
  clonedSpline->m_steps  = m_steps;   // Needed for T2D compatibility
  clonedSpline->m_width  = m_width;   // Needed for T2D compatibility
  for (int i = 0; i < (int)m_posPathParams.size(); i++)
    clonedSpline->m_posPathParams.push_back(
        (TDoubleParam *)m_posPathParams[i]->clone());
  return clonedSpline;
}

//-----------------------------------------------------------------------------

const TStroke *TStageObjectSpline::getStroke() const { return m_stroke; }

//-----------------------------------------------------------------------------

void TStageObjectSpline::updatePosPathKeyframes(TStroke *oldSpline,
                                                TStroke *newSpline) {
  if (m_posPathParams.empty()) return;
  PosPathKeyframesUpdater updater(oldSpline, newSpline);
  for (int i = 0; i < (int)m_posPathParams.size(); i++) {
    updater.update(m_posPathParams[i]);
  }
}

//-----------------------------------------------------------------------------

void TStageObjectSpline::setStroke(TStroke *stroke) {
  if (stroke != m_stroke) {
    if (!m_posPathParams.empty() && stroke != 0 && m_stroke != 0)
      updatePosPathKeyframes(m_stroke, stroke);
    delete m_stroke;
    m_stroke = stroke;
  }
}

//-----------------------------------------------------------------------------

void TStageObjectSpline::setPlane(double rotationX, double rotationY,
                                  double zOffset) {
  if (!std::isfinite(rotationX) || !std::isfinite(rotationY) ||
      !std::isfinite(zOffset))
    throw TException("Invalid motion path plane");
  m_plane      = {rotationX, rotationY, zOffset};
  const auto r = otam::rotation(rotationX, rotationY, 0);
  m_axisX      = {r[0], r[4], r[8]};
  m_axisY      = {r[1], r[5], r[9]};
}

T3DPointD TStageObjectSpline::mapPoint(const TPointD &source) const {
  if (!m_plane.rotationX && !m_plane.rotationY)
    return {source, m_plane.zOffset};
  const TPointD origin = m_stroke->getControlPoint(0);
  const auto delta     = source - origin;
  return T3DPointD(origin, m_plane.zOffset) + m_axisX * delta.x +
         m_axisY * delta.y;
}

T3DPointD TStageObjectSpline::sample(double percent, double *aimAngle) const {
  const double length   = m_stroke->getLength();
  const double distance = length * percent * 0.01;
  if (aimAngle && length > 1e-5) {
    const auto speed = m_stroke->getSpeedAtLength(distance);
    if (!isSpatial()) {
      *aimAngle += rad2degree(atan(speed));
    } else {
      // Autorotate remains a roll. Looking straight down a segment has
      // no well-defined heading, so retain the keyed rotation there.
      const auto direction = m_axisX * speed.x + m_axisY * speed.y;
      if (norm2(direction.xy()) > 1e-20 * norm2(speed))
        *aimAngle += rad2degree(atan(direction.xy()));
    }
  }
  return mapPoint(m_stroke->getPointAtLength(distance));
}

bool TStageObjectSpline::setFromStroke(
    const TStroke &source, const std::array<double, 16> &placement) {
  if (source.getLength() <= 1e-5) return false;
  const T3DPointD u(placement[0], placement[4], placement[8]);
  const T3DPointD v(placement[1], placement[5], placement[9]);
  auto normal = cross(u, v);
  if (norm2(normal) <= 1e-24) return false;
  // Keep reflected drawings reflected in the editable stroke. The two
  // tilt angles describe the plane, and the remaining affine captures
  // roll, scale and shear without flattening an edge-on drawing.
  if (normal.z < 0) normal = -normal;
  const double horizontal = std::hypot(normal.x, normal.z);
  const double rx         = rad2degree(std::atan2(-normal.y, horizontal));
  const double ry = horizontal ? rad2degree(std::atan2(normal.x, normal.z)) : 0;
  const auto first = source.getControlPoint(0);
  const auto pivot = otam::transform(placement, {{first.x, first.y, 0}});
  setPlane(rx, ry, pivot[2]);
  const TAffine inPlane(m_axisX * u, m_axisX * v, 0, m_axisY * u, m_axisY * v,
                        0);
  auto stroke = std::make_unique<TStroke>(source);
  stroke->transform(TTranslation(pivot[0], pivot[1]) * inPlane *
                    TTranslation(-first.x, -first.y));
  setStroke(stroke.release());
  return true;
}

namespace {
using Attributes = std::map<std::string, std::string>;

Attributes planeAttributes(const TStageObjectSpline::Plane &plane) {
  auto number = [](double v) {
    return QString::number(v, 'g', 17).toStdString();
  };
  return {{"tiltX", number(plane.rotationX)},
          {"tiltY", number(plane.rotationY)},
          {"pathZ", number(plane.zOffset)}};
}

TStageObjectSpline::Plane readPlane(TIStream &is) {
  auto number = [&](const char *name) {
    const auto value = is.getTagAttribute(name);
    if (value.empty()) return 0.0;
    bool ok      = false;
    const auto v = QString::fromStdString(value).toDouble(&ok);
    if (!ok || !std::isfinite(v)) throw TException("Invalid motion path plane");
    return v;
  };
  return {number("tiltX"), number("tiltY"), number("pathZ")};
}
}  // namespace

void TStageObjectSpline::saveMotionPath(TOStream &os) const {
  if (isSpatial()) os.openCloseChild("pathPlane", planeAttributes(m_plane));
  for (int i = 0; i < m_stroke->getControlPointCount(); ++i) {
    const auto p = m_stroke->getControlPoint(i);
    os << p.x << p.y << p.thick;
  }
}

void TStageObjectSpline::loadData(TIStream &is) {
  std::vector<TThickPoint> points;
  Plane plane;
  VersionNumber tnzVersion = is.getVersion();
  if (tnzVersion < VersionNumber(1, 16)) {
    std::string tag;
    if (is.matchTag(tag)) {
      if (tag != "pathPlane" || !is.isBeginEndTag())
        throw TException("Unexpected motion path header");
      plane = readPlane(is);
    }
    while (!is.eos()) {
      TThickPoint p;
      is >> p.x >> p.y >> p.thick;
      if (!is) throw TException("Incomplete motion path point");
      points.push_back(p);
    }
  } else {
    std::string tagName;
    while (is.matchTag(tagName)) {
      if (tagName == "splineId")
        is >> m_id;
      else if (tagName == "name")
        is >> m_name;
      else if (tagName == "pos")
        is >> m_dagNodePos.x >> m_dagNodePos.y;
      else if (tagName == "color") {  // Needed for T2D compatibility
        m_externalDataFound = true;
        is >> m_color;
      } else if (tagName == "width") {  // Needed for T2D compatibility
        m_externalDataFound = true;
        is >> m_width;
      } else if (tagName == "steps") {  // Needed for T2D compatibility
        m_externalDataFound = true;
        is >> m_steps;
      } else if (tagName == "isOpened") {
        int v = 0;
        is >> v;
        m_isOpened = (bool)v;
      } else if (tagName == "active") {  // Needed for T2D compatibility
        m_externalDataFound = true;
        int v               = 0;
        is >> v;
        m_active = (bool)v;
      } else if (tagName == "stroke") {
        plane = readPlane(is);
        int i, n = 0;
        is >> n;
        for (i = 0; i < n; i++) {
          TThickPoint p;
          is >> p.x >> p.y >> p.thick;
          points.push_back(p);
        }
      } else if (tagName ==
                 "interpolationStroke") {  // Needed for T2D compatibility
        m_externalDataFound = true;
        m_interpolationStroke.clear();
        int i, n = 0;
        is >> n;
        for (i = 0; i < n; i++) {
          TPointD p;
          is >> p.x >> p.y;
          m_interpolationStroke.push_back(p);
        }
      }
      is.matchEndTag();
    }
  }
  if (points.empty() || (points.size() > 2 && points.size() % 2 == 0))
    throw TException("Invalid motion path control points");
  auto stroke = std::make_unique<TStroke>(points);
  setPlane(plane.rotationX, plane.rotationY, plane.zOffset);
  delete m_stroke;
  m_stroke = stroke.release();
}

//-----------------------------------------------------------------------------

void TStageObjectSpline::saveData(TOStream &os) {
  const TStroke *stroke = getStroke();
  os.child("splineId") << (int)m_id;
  if (!m_name.empty()) os.child("name") << m_name;
  os.child("isOpened") << (int)m_isOpened;
  os.child("pos") << m_dagNodePos.x << m_dagNodePos.y;
  if (m_externalDataFound) {  // Needed for T2D compatibility
    os.child("color") << (int)m_color;
    os.child("active") << (int)m_active;
    os.child("steps") << (int)m_steps;
    os.child("width") << (int)m_width;
  }
  // Older readers can still use the original, untilted XY stroke.
  if (isSpatial())
    os.openChild("stroke", planeAttributes(m_plane));
  else
    os.openChild("stroke");
  int n = stroke->getControlPointCount();
  os << n;
  for (int i = 0; i < n; i++) {
    TThickPoint p = stroke->getControlPoint(i);
    os << p.x << p.y << p.thick;
  }
  os.closeChild();
  if (m_externalDataFound) {  // Needed for T2D compatibility
    n = m_interpolationStroke.size();
    if (n) {
      os.openChild("interpolationStroke");
      os << n;
      for (auto p : m_interpolationStroke) {
        os << p.x << p.y;
      }
      os.closeChild();
    }
  }
}

//-----------------------------------------------------------------------------

void TStageObjectSpline::setId(int id) { m_id = id; }

//-----------------------------------------------------------------------------

int TStageObjectSpline::getId() const { return m_id; }

//-----------------------------------------------------------------------------

std::string TStageObjectSpline::getName() const {
  if (m_name == "") return "Path" + std::to_string(m_id + 1);
  return m_name;
}

//-----------------------------------------------------------------------------

std::string TStageObjectSpline::getIconId() { return "spline" + m_idBase; }

//-----------------------------------------------------------------------------

void TStageObjectSpline::addParam(TDoubleParam *param) {
  for (int i = 0; i < (int)m_posPathParams.size(); i++)
    if (param == m_posPathParams[i]) return;
  m_posPathParams.push_back(param);
  param->addRef();
}

//-----------------------------------------------------------------------------

void TStageObjectSpline::removeParam(TDoubleParam *param) {
  std::vector<TDoubleParam *>::iterator it =
      std::find(m_posPathParams.begin(), m_posPathParams.end(), param);
  if (it == m_posPathParams.end()) return;
  (*it)->release();
  m_posPathParams.erase(it);
}
