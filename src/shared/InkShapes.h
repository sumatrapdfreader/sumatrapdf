/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

// Ported from the SumatraPDF+ fork by tinypocket
// (github.com/tinypocket/sumatrapdf, branch sumatraplus-ui-updates).
// what a freehand stroke turns into when the pen is held still at its end
enum class InkShapeKind {
    None,
    Line,    // points: start, end
    Rect,    // points: two opposite corners (axis-aligned)
    Ellipse, // points: two opposite corners of its bounding box
    Polygon, // points: the vertices (a triangle or a tilted quadrilateral)
};

struct InkShape {
    InkShapeKind kind = InkShapeKind::None;
    Vec<PointF> points;
};

bool RecognizeInkShape(const Vec<PointF>& stroke, InkShape& out);
