/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include <float.h>
#include "gui/Dpi.h"
#include "gui/UIModels.h"
#include "Settings.h"
#include "AppSettings.h"
#include "Translations.h"
#include "DisplayMode.h"
#include "DocController.h"
#include "EngineBase.h"
#include "DisplayModel.h"
#include "MeasurementToolbarCommon.h"

int PointsNeeded(MeasureTool tool) {
    if (IsPolygonTool(tool)) return kMaxMeasurePoints;
    if (tool == MeasureTool::Count) return 1;
    return tool == MeasureTool::Radius ? 3 : 2;
}

double Dist(PointF a, PointF b) {
    double dx = (double)b.x - a.x;
    double dy = (double)b.y - a.y;
    return sqrt((dx * dx) + (dy * dy));
}

// center and radius of the circle through a, b, c; false if they're on a line
bool Circle(PointF a, PointF b, PointF c, PointF* center, double* r) {
    double ax = a.x, ay = a.y, bx = b.x, by = b.y, cx = c.x, cy = c.y;
    double d = 2 * ((ax * (by - cy)) + (bx * (cy - ay)) + (cx * (ay - by)));
    if (fabs(d) < 1e-9) {
        return false;
    }
    double a2 = (ax * ax) + (ay * ay);
    double b2 = (bx * bx) + (by * by);
    double c2 = (cx * cx) + (cy * cy);
    double ux = ((a2 * (by - cy)) + (b2 * (cy - ay)) + (c2 * (ay - by))) / d;
    double uy = ((a2 * (cx - bx)) + (b2 * (ax - cx)) + (c2 * (bx - ax))) / d;
    *center = PointF((float)ux, (float)uy);
    *r = Dist(*center, a);
    return true;
}

// the points of m that are set, with the cursor as the next one while it's
// being clicked
int MeasurementPoints(MeasurementState* bar, const Measurement& m, bool inProgress, PointF* pts) {
    int n = inProgress ? PointsNeeded(m.tool) : m.n;
    if (!inProgress) {
        for (int i = 0; i < n; i++) {
            pts[i] = m.pts[i];
        }
        return n;
    }
    for (int i = 0; i < bar->nPts; i++) {
        pts[i] = m.pts[i];
    }
    int k = bar->nPts;
    if (bar->haveHover && k < n) {
        pts[k++] = bar->hover;
    }
    return k;
}

//--- arithmetic in the known length field: "100-20", "2*50", "25/2", "(3+1)*2"

struct ExprParser {
    const char* s;
    bool ok = true;

    void SkipWs() {
        while (*s == ' ' || *s == '\t') {
            s++;
        }
    }

    double Factor() {
        SkipWs();
        if (*s == '-') {
            s++;
            return -Factor();
        }
        if (*s == '(') {
            s++;
            double v = Expr();
            SkipWs();
            if (*s != ')') {
                ok = false;
                return 0;
            }
            s++;
            return v;
        }
        char* end = nullptr;
        double v = strtod(s, &end);
        if (end == s) {
            ok = false;
            return 0;
        }
        s = end;
        return v;
    }

    double Term() {
        double v = Factor();
        for (;;) {
            SkipWs();
            if (*s == '*') {
                s++;
                v *= Factor();
            } else if (*s == '/') {
                s++;
                v /= Factor();
            } else {
                return v;
            }
        }
    }

    double Expr() {
        double v = Term();
        for (;;) {
            SkipWs();
            if (*s == '+') {
                s++;
                v += Term();
            } else if (*s == '-') {
                s++;
                v -= Term();
            } else {
                return v;
            }
        }
    }
};

bool EvalLength(Str text, double* out) {
    ExprParser p{CStrTemp(text)};
    double v = p.Expr();
    p.SkipWs();
    if (!p.ok || *p.s != 0) {
        return false;
    }
    *out = v;
    return true;
}

bool IsPolygonTool(MeasureTool tool) {
    return tool == MeasureTool::Polygon || tool == MeasureTool::Perimeter || tool == MeasureTool::Volume;
}

struct ScalePreset {
    const char* label;
    double unitsPerInch;
    const char* unit;
};
static const ScalePreset kScalePresets[] = {
    {"1:10", 0.254, "m"},       {"1:20", 0.508, "m"},       {"1:50", 1.27, "m"},          {"1:100", 2.54, "m"},
    {"1:200", 5.08, "m"},       {"1:500", 12.7, "m"},       {"1/16 in = 1 ft", 16, "ft"}, {"1/8 in = 1 ft", 8, "ft"},
    {"1/4 in = 1 ft", 4, "ft"}, {"1/2 in = 1 ft", 2, "ft"}, {"1 in = 1 ft", 1, "ft"},
};
void ListScalePresets(StrVec& items) {
    items.Append(Tr("Current scale"));
    for (auto& preset : kScalePresets) items.Append(Str(preset.label));
}
bool SetScalePreset(MeasurementState* bar, int index, double defaultScale) {
    if (index < 1 || index > dimofi(kScalePresets)) return false;
    auto& preset = kScalePresets[index - 1];
    bar->scale = defaultScale * preset.unitsPerInch / kPointsPerInch;
    str::ReplaceWithCopy(&bar->unit, Str(preset.unit));
    return true;
}

static double PolygonValue(MeasureTool tool, const PointF* pts, int n, double scale, double depth) {
    double sum = 0;
    for (int i = 0; i < n; i++) {
        PointF a = pts[i], b = pts[(i + 1) % n];
        if (tool == MeasureTool::Perimeter)
            sum += Dist(a, b);
        else
            sum += (double)a.x * b.y - (double)a.y * b.x;
    }
    if (tool == MeasureTool::Perimeter) return sum * scale;
    return fabs(sum) * 0.5 * scale * scale * (tool == MeasureTool::Volume ? depth : 1);
}

// Close a polygon by clicking its first vertex. A depth belongs to the
// footprint being drawn, so subsequent edits don't change completed volumes.
bool AddMeasurementPoint(MeasurementState* bar, int pageNo, PointF p, double tolerance, Str depth) {
    Measurement& m = bar->cur;
    if (!bar->nPts) {
        m = {};
        m.tool = bar->tool;
        m.pageNo = pageNo;
        if (m.tool == MeasureTool::Volume) {
            double d = 0;
            if (!EvalLength(depth, &d) || !isfinite(d) || d <= 0 || d > FLT_MAX || (float)d == 0) return false;
            m.depth = (float)d;
        }
    }
    bool close = IsPolygonTool(m.tool) && bar->nPts >= 3 && Dist(m.pts[0], p) <= tolerance;
    if (!close) m.pts[bar->nPts++] = p;
    bar->hover = p;
    bar->haveHover = true;
    if (!close && bar->nPts < PointsNeeded(m.tool)) return true;
    m.n = bar->nPts;
    bar->nPts = 0;
    if (m.tool == MeasureTool::Calibrate) {
        bar->calib = m;
        bar->haveCalib = true;
    } else {
        if (m.tool == MeasureTool::Count) m.number = ++bar->counts;
        VecAppend(bar->done, m);
    }
    return true;
}

// One record per finished measurement. Only store page coordinates, so a
// changed calibration recalculates all the labels consistently.
void SaveMeasurements(MeasurementState* bar, FileState* fs) {
    if (!fs) return;
    str::Builder out;
    for (auto& m : bar->done) {
        if (len(out)) out.AppendChar(';');
        out.Append(fmt("%d,%d,%.9g", m.pageNo, (int)m.tool, m.depth));
        for (int i = 0; i < m.n; i++) out.Append(fmt(" %.9g,%.9g", m.pts[i].x, m.pts[i].y));
    }
    str::ReplaceWithCopy(&fs->measurements, ToStr(out));
    ScheduleSaveSettings();
}

void LoadMeasurements(MeasurementState* bar, FileState* fs, int pages) {
    if (!fs || !len(fs->measurements)) return;
    StrVec records;
    Split(&records, fs->measurements, StrL(";"), true);
    for (Str record : records) {
        StrVec fields;
        Split(&fields, record, StrL(" "), true);
        int n = len(fields) - 1;
        if (n < 1 || n > kMaxMeasurePoints) continue;
        Measurement m;
        int tool = 0;
        if (str::IsNull(str::Parse(fields[0], "%d,%d,%f%$", &m.pageNo, &tool, &m.depth)) || m.pageNo < 1 ||
            m.pageNo > pages || tool < 0 || tool > (int)MeasureTool::Count || tool == (int)MeasureTool::Calibrate ||
            !isfinite(m.depth) || m.depth <= 0)
            continue;
        m.tool = (MeasureTool)tool;
        if (IsPolygonTool(m.tool) ? n < 3 : n != PointsNeeded(m.tool)) continue;
        for (int i = 0; i < n; i++) {
            auto& p = m.pts[i];
            if (str::IsNull(str::Parse(fields[i + 1], "%f,%f%$", &p.x, &p.y)) || !isfinite(p.x) || !isfinite(p.y) ||
                fabs(p.x) > 1e8 || fabs(p.y) > 1e8)
                break;
            m.n++;
        }
        if (m.n != n) continue;
        if (m.tool == MeasureTool::Count) m.number = ++bar->counts;
        VecAppend(bar->done, m);
    }
}

TempStr MeasurementsCsvTemp(MeasurementState* bar) {
    str::Builder out;
    out.Append(StrL("\xEF\xBB\xBFpage,type,value,unit,depth\r\n"));
    double s = bar->scale;
    const char* names[] = {"length", "area", "radius", "guide", "calibrate", "polygon", "perimeter", "volume", "count"};
    for (auto& m : bar->done) {
        out.Append(fmt("%d,%s,", m.pageNo, Str(names[(int)m.tool])));
        if (m.tool == MeasureTool::Count) {
            out.Append(StrL("1,,\r\n"));
            continue;
        }
        auto* p = m.pts;
        double v = 0;
        if (IsPolygonTool(m.tool))
            v = PolygonValue(m.tool, p, m.n, s, m.depth);
        else if (m.tool == MeasureTool::Length)
            v = Dist(p[0], p[1]) * s;
        else if (m.tool == MeasureTool::Area)
            v = fabs((double)(p[1].x - p[0].x) * (p[1].y - p[0].y)) * s * s;
        else {
            PointF center;
            if (m.tool == MeasureTool::Guide || !Circle(p[0], p[1], p[2], &center, &v)) {
                out.Append(StrL(",,\r\n"));
                continue;
            }
            v *= s;
        }
        out.Append(fmt("%.9g,\"", v));
        Str unit = bar->unit;
        str::TrimWsBoth(unit);
        if (len(unit) && strchr("=+-@", unit.s[0])) out.AppendChar('\'');
        out.Append(str::ReplaceTemp(unit, StrL("\""), StrL("\"\"")));
        if (m.tool == MeasureTool::Area || m.tool == MeasureTool::Polygon) out.Append(StrL("\xC2\xB2"));
        if (m.tool == MeasureTool::Volume) out.Append(StrL("\xC2\xB3"));
        out.Append(StrL("\","));
        if (m.tool == MeasureTool::Volume) out.Append(fmt("%.9g", m.depth));
        out.Append(StrL("\r\n"));
    }
    return str::DupTemp(ToStr(out));
}

TempStr MeasurementTextTemp(MeasurementState* bar, const Measurement& m, int n, const PointF* pts) {
    double s = bar->scale;
    Str u = bar->unit;
    if (m.tool == MeasureTool::Count) return fmt("#%d", m.number);
    if (IsPolygonTool(m.tool)) {
        if (n < 3) return {};
        double v = PolygonValue(m.tool, pts, n, s, m.depth);
        const char* suffix = m.tool == MeasureTool::Volume    ? "\xC2\xB3"
                             : m.tool == MeasureTool::Polygon ? "\xC2\xB2"
                                                              : "";
        return fmt("%.5g %s%s", v, u, Str(suffix));
    }
    // nothing to say yet about a measurement whose points are the same
    if (n < 2 || Dist(pts[0], pts[1]) <= 0) {
        return {};
    }
    switch (m.tool) {
        case MeasureTool::Length:
        case MeasureTool::Calibrate: {
            double dx = fabs((double)pts[1].x - pts[0].x) * s;
            double dy = fabs((double)pts[1].y - pts[0].y) * s;
            return fmt("%.4g %s (x %.4g, y %.4g)", Dist(pts[0], pts[1]) * s, u, dx, dy);
        }
        case MeasureTool::Area: {
            double dx = fabs((double)pts[1].x - pts[0].x) * s;
            double dy = fabs((double)pts[1].y - pts[0].y) * s;
            return fmt("%.4g \xC3\x97 %.4g = %.4g %s\xC2\xB2", dx, dy, dx * dy, u);
        }
        case MeasureTool::Radius: {
            PointF c;
            double r = 0;
            if (n < 3 || !Circle(pts[0], pts[1], pts[2], &c, &r)) {
                return {};
            }
            return fmt("R %.4g %s", r * s, u);
        }
        default:
            return {};
    }
    return {};
}

//--- clicks on the page

// pixels at the screen point pt, in page units of pageNo
double ScreenToPageDist(DisplayModel* dm, int pageNo, Point pt, int px) {
    PointF a = dm->CvtFromScreen(pt, pageNo);
    PointF b = dm->CvtFromScreen(Point{pt.x + px, pt.y}, pageNo);
    return Dist(a, b);
}

static double DistToSegment(PointF p, PointF a, PointF b) {
    double dx = (double)b.x - a.x;
    double dy = (double)b.y - a.y;
    double l2 = (dx * dx) + (dy * dy);
    if (l2 <= 0) {
        return Dist(p, a);
    }
    double t = (((double)p.x - a.x) * dx + ((double)p.y - a.y) * dy) / l2;
    t = limitValue(t, 0.0, 1.0);
    return Dist(p, PointF((float)(a.x + t * dx), (float)(a.y + t * dy)));
}

// how far p is from what m draws
static double DistToMeasurement(PointF p, const Measurement& m) {
    const PointF* q = m.pts;
    if (m.tool == MeasureTool::Count) return Dist(p, q[0]);
    if (IsPolygonTool(m.tool)) {
        double nearest = DBL_MAX;
        for (int i = 0; i < m.n; i++) nearest = std::min(nearest, DistToSegment(p, q[i], q[(i + 1) % m.n]));
        return nearest;
    }
    switch (m.tool) {
        case MeasureTool::Area: {
            PointF c1(q[1].x, q[0].y);
            PointF c2(q[0].x, q[1].y);
            double d = DistToSegment(p, q[0], c1);
            d = std::min(d, DistToSegment(p, c1, q[1]));
            d = std::min(d, DistToSegment(p, q[1], c2));
            return std::min(d, DistToSegment(p, c2, q[0]));
        }
        case MeasureTool::Radius: {
            PointF c;
            double r = 0;
            if (!Circle(q[0], q[1], q[2], &c, &r)) {
                return DBL_MAX;
            }
            return fabs(Dist(p, c) - r);
        }
        case MeasureTool::Guide: {
            // the line through the two points, not just between them
            double dx = (double)q[1].x - q[0].x;
            double dy = (double)q[1].y - q[0].y;
            double l = sqrt((dx * dx) + (dy * dy));
            if (l <= 0) {
                return Dist(p, q[0]);
            }
            return fabs((dx * ((double)q[0].y - p.y)) - (dy * ((double)q[0].x - p.x))) / l;
        }
        default:
            return DistToSegment(p, q[0], q[1]);
    }
}

// Ctrl + click: deletes the measurement nearest to pt, if one is in reach
bool EraseAt(MeasurementState* bar, DisplayModel* dm, int pageNo, Point pt) {
    PointF p = dm->CvtFromScreen(pt, pageNo);
    double best = ScreenToPageDist(dm, pageNo, pt, DpiScale(kHitPx));
    int found = -1;
    for (int i = 0; i < len(bar->done); i++) {
        if (bar->done[i].pageNo != pageNo) {
            continue;
        }
        double d = DistToMeasurement(p, bar->done[i]);
        if (d <= best) {
            best = d;
            found = i;
        }
    }
    if (found < 0) {
        return false;
    }
    VecRemoveAt(bar->done, found);
    bar->counts = 0;
    for (auto& m : bar->done)
        if (m.tool == MeasureTool::Count) m.number = ++bar->counts;
    return true;
}

//--- for tests

// state: "show=1 page=1 complete=1 count=2 scale=.. length=.. area=.. radius=.. unit=m x=.. y=.."
// length / area / radius are of the measurement being made, else the last one
TempStr MeasurementTestStateTemp(MeasurementState* bar) {
    const Measurement* m = nullptr;
    bool inProgress = bar->nPts > 0;
    if (inProgress) {
        m = &bar->cur;
    } else if (bar->tool == MeasureTool::Calibrate && bar->haveCalib) {
        m = &bar->calib;
    } else if (len(bar->done) > 0) {
        m = &bar->done[len(bar->done) - 1];
    }
    double lengthV = 0, area = 0, radius = 0;
    int page = 0;
    if (m) {
        PointF pts[kMaxMeasurePoints];
        int n = MeasurementPoints(bar, *m, inProgress, pts);
        page = m->pageNo;
        if (n >= 2) {
            lengthV = Dist(pts[0], pts[1]) * bar->scale;
            area = fabs(((double)pts[1].x - pts[0].x) * ((double)pts[1].y - pts[0].y)) * bar->scale * bar->scale;
        }
        PointF c;
        if (n >= 3 && Circle(pts[0], pts[1], pts[2], &c, &radius)) {
            radius *= bar->scale;
        }
    }
    return fmt("show=1 page=%d complete=%d count=%d scale=%.9g length=%.9g area=%.9g radius=%.9g unit=%s x=%.6g y=%.6g",
               page, inProgress ? 0 : 1, len(bar->done), bar->scale, lengthV, area, radius, bar->unit, bar->lastPt.x,
               bar->lastPt.y);
}
