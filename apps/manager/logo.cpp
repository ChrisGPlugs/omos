// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// Each outline is filled in level strips cut at its points and at its gradient's stops, so the colours between them are the
// GPU's own; the strokes over the fills' edges fade out over a pixel, as XODK's shapes have no anti-aliasing.

#include "logo.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <span>
#include <vector>
#include <xodk.hpp>

#include "logo_shapes.hpp"

namespace omos::logo {

namespace {

namespace ui = xodk::ui;
namespace canvas = xodk::graphics::canvas;
using canvas::Colour;
using canvas::Point;
using canvas::Vertex;

// The fade, in seconds from the first frame: the letters, then the fadas from metal to green with their glow.
constexpr float LETTERS_TIME = 0.35f, LIGHT_START = 0.3f, LIGHT_TIME = 0.5f;
// The glow's slow pulse: how far it dims, and its speed (a turn in about 5 s).
constexpr float PULSE_DEPTH = 0.3f, PULSE_SPEED = 1.25f;

struct Mesh {
    std::vector<Vertex> vertices;
    std::vector<int> indexes;
    std::vector<Vertex> shown;  // the vertices as drawn while they fade or pulse
};

struct Stop {
    float at;
    uint32_t colour;
};
// The splash's gradients (make_omos_splash.py).
constexpr Stop METAL[] = {{0, 0xC9D3C2}, {0.56f, 0x5E6B58}, {0.6f, 0x2A3326}, {1, 0x6F7D67}};
constexpr Stop GREEN[] = {{0, 0xF4FFE6}, {0.5f, 0xC9F58A}, {0.5f, 0x8BE31F}, {1, 0x3C7A0C}};

struct Gradient {
    std::span<const Stop> stops;
    float top, bottom;
};
constexpr Gradient METAL_FILL = {METAL, shapes::METAL_TOP, shapes::METAL_BOTTOM};
constexpr Gradient GREEN_FILL = {GREEN, shapes::GREEN_TOP, shapes::GREEN_BOTTOM};

struct State {
    Mesh letters;       // with their outlines, the tagline and its brackets
    Mesh metalFadas;    // as the splash starts
    Mesh greenFadas;    // as it ends
    Mesh glow;
    float pixel = 1;    // an output pixel, in units
    float start = -1;   // GetTime at the first frame
    float phase = 0;    // the pulse's
};

State state;

Point At(const shapes::Point &p)
{
    return Point{static_cast<float>(p.x) * shapes::UNIT, static_cast<float>(p.y) * shapes::UNIT};
}

std::vector<Point> PointsOf(const shapes::Line &line)
{
    std::vector<Point> points;
    for (int i = 0; i < line.count; i++)
        points.push_back(At(shapes::POINTS[line.first + i]));
    return points;
}

int Add(Mesh &mesh, Point position, Colour colour)
{
    mesh.vertices.push_back(Vertex{position, colour, Point{0, 0}});
    return static_cast<int>(mesh.vertices.size()) - 1;
}

void AddQuad(Mesh &mesh, int a, int b, int c, int d)
{
    mesh.indexes.insert(mesh.indexes.end(), {a, b, c, a, c, d});
}

// The gradient's colour at y, in the part of it that holds inside (the middle of the strip y is an edge of).
Colour ColourAt(const Gradient &gradient, float y, float inside)
{
    float height = gradient.bottom - gradient.top;
    float middle = (inside - gradient.top) / height;
    size_t i = 0;
    while (i + 2 < gradient.stops.size() && gradient.stops[i + 1].at <= middle)
        i++;
    const Stop &from = gradient.stops[i], &to = gradient.stops[i + 1];
    float t = to.at > from.at ? std::clamp(((y - gradient.top) / height - from.at) / (to.at - from.at), 0.0f, 1.0f) : 1.0f;
    Colour a = ui::MakeColour(from.colour), b = ui::MakeColour(to.colour);
    return Colour{a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, 1};
}

// Fills what an odd number of the lines goes round.
void Fill(Mesh &mesh, std::span<const shapes::Line> lines, const Gradient &gradient)
{
    struct Edge {
        Point top, bottom;
        float XAt(float y) const { return top.x + (bottom.x - top.x) * (y - top.y) / (bottom.y - top.y); }
    };
    std::vector<Edge> edges;
    std::vector<float> levels;
    for (const shapes::Line &line : lines) {
        std::vector<Point> points = PointsOf(line);
        for (size_t i = 0; i < points.size(); i++) {
            Point a = points[i], b = points[(i + 1) % points.size()];
            levels.push_back(a.y);
            if (a.y != b.y)
                edges.push_back(a.y < b.y ? Edge{a, b} : Edge{b, a});
        }
    }
    auto [lowest, highest] = std::minmax_element(levels.begin(), levels.end());
    float top = *lowest, bottom = *highest;
    for (const Stop &stop : gradient.stops) {
        float y = gradient.top + stop.at * (gradient.bottom - gradient.top);
        if (y > top && y < bottom)
            levels.push_back(y);
    }
    std::sort(levels.begin(), levels.end());
    levels.erase(std::unique(levels.begin(), levels.end()), levels.end());
    for (size_t i = 0; i + 1 < levels.size(); i++) {
        float y0 = levels[i], y1 = levels[i + 1], middle = (y0 + y1) / 2;
        std::vector<const Edge *> crossed;
        for (const Edge &edge : edges) {
            if (edge.top.y < middle && edge.bottom.y > middle)
                crossed.push_back(&edge);
        }
        std::sort(crossed.begin(), crossed.end(), [middle](const Edge *a, const Edge *b) { return a->XAt(middle) < b->XAt(middle); });
        Colour upper = ColourAt(gradient, y0, middle), lower = ColourAt(gradient, y1, middle);
        for (size_t k = 0; k + 1 < crossed.size(); k += 2)
            AddQuad(mesh, Add(mesh, {crossed[k]->XAt(y0), y0}, upper), Add(mesh, {crossed[k + 1]->XAt(y0), y0}, upper),
                    Add(mesh, {crossed[k + 1]->XAt(y1), y1}, lower), Add(mesh, {crossed[k]->XAt(y1), y1}, lower));
    }
}

Point Normal(Point a, Point b)
{
    float length = std::max(std::hypot(b.x - a.x, b.y - a.y), 1e-4f);
    return Point{(b.y - a.y) / length, (a.x - b.x) / length};
}

// Where a line one unit away from point i's two sides turns the corner, from the point; at most limit away.
Point Outwards(const std::vector<Point> &points, size_t i, bool closed, float limit)
{
    size_t n = points.size();
    bool first = i == 0 && !closed, last = i + 1 == n && !closed;
    Point before = first ? Normal(points[0], points[1]) : Normal(points[(i + n - 1) % n], points[i]);
    Point after = last ? before : Normal(points[i], points[(i + 1) % n]);
    Point sum = {before.x + after.x, before.y + after.y};
    float length = std::max(std::hypot(sum.x, sum.y), 1e-3f);
    float scale = std::min(2 / length, limit) / length;
    return Point{sum.x * scale, sum.y * scale};
}

// The points of a line across itself: how far out, and how strong its colour is there.
struct Ring {
    float distance;
    float alpha;
};

void AddRings(Mesh &mesh, const std::vector<Point> &points, bool closed, std::span<const Ring> rings, Colour colour, float limit)
{
    int first = static_cast<int>(mesh.vertices.size()), across = static_cast<int>(rings.size());
    for (size_t i = 0; i < points.size(); i++) {
        Point out = Outwards(points, i, closed, limit);
        for (const Ring &ring : rings)
            Add(mesh, {points[i].x + out.x * ring.distance, points[i].y + out.y * ring.distance}, {colour.r, colour.g, colour.b, colour.a * ring.alpha});
    }
    int count = static_cast<int>(points.size());
    for (int i = 0; i < (closed ? count : count - 1); i++) {
        int a = first + i * across, b = first + (i + 1) % count * across;
        for (int k = 0; k + 1 < across; k++)
            AddQuad(mesh, a + k, b + k, b + k + 1, a + k + 1);
    }
}

// A line of width units whose sides fade out over a pixel; one thinner than a pixel is fainter instead.
void Stroke(Mesh &mesh, std::span<const shapes::Line> lines, float width, Colour colour)
{
    float outer = (width + state.pixel) / 2, inner = std::max((width - state.pixel) / 2, 0.0f);
    float strength = std::min(width / state.pixel, 1.0f);
    const Ring rings[] = {{-outer, 0}, {-inner, strength}, {inner, strength}, {outer, 0}};
    constexpr float LIMIT = 2;
    for (const shapes::Line &line : lines) {
        std::vector<Point> points = PointsOf(line), piece;
        if (line.closed) {
            AddRings(mesh, points, true, rings, colour, LIMIT);
            continue;
        }
        // A letter's stroke that turns back on itself (N, M) is drawn as two lines that meet: its corner has no room for the sides.
        for (size_t i = 0; i < points.size(); i++) {
            piece.push_back(points[i]);
            if (i == 0 || i + 1 == points.size())
                continue;
            Point before = Normal(points[i - 1], points[i]), after = Normal(points[i], points[i + 1]);
            if (before.x * after.x + before.y * after.y < -0.1f) {
                AddRings(mesh, piece, false, rings, colour, LIMIT);
                piece = {points[i]};
            }
        }
        AddRings(mesh, piece, false, rings, colour, LIMIT);
    }
}

// The light behind a fada: the big round one, and the closer one of its own shape.
void AddHalo(Mesh &mesh, Point centre)
{
    constexpr int SIDES = 32, RINGS = static_cast<int>(std::size(shapes::HALO_PROFILE));
    Colour colour = ui::MakeColour(0x8BE31F);
    int first = static_cast<int>(mesh.vertices.size());
    for (int side = 0; side < SIDES; side++) {
        float angle = 6.2831853f * static_cast<float>(side) / SIDES;
        for (int ring = 0; ring < RINGS; ring++) {
            float r = shapes::HALO_REACH * static_cast<float>(ring) / (RINGS - 1);
            Add(mesh, {centre.x + r * std::cos(angle), centre.y + r * std::sin(angle)}, {colour.r, colour.g, colour.b, shapes::HALO_ALPHA * shapes::HALO_PROFILE[ring]});
        }
    }
    for (int side = 0; side < SIDES; side++) {
        int a = first + side * RINGS, b = first + (side + 1) % SIDES * RINGS;
        for (int ring = 0; ring + 1 < RINGS; ring++)
            AddQuad(mesh, a + ring, b + ring, b + ring + 1, a + ring + 1);
    }
}

void AddCloseGlow(Mesh &mesh, const std::vector<Point> &points)
{
    // A blurred edge falls off as half the complementary error function of the distance.
    constexpr int STEPS = 6;
    Ring rings[STEPS + 1];
    float signedArea = 0;
    for (size_t i = 0; i < points.size(); i++) {
        Point a = points[i], b = points[(i + 1) % points.size()];
        signedArea += a.x * b.y - b.x * a.y;
    }
    float out = signedArea > 0 ? 1.0f : -1.0f;
    for (int i = 0; i <= STEPS; i++) {
        float distance = 2.6f * shapes::GLOW_BLUR * static_cast<float>(i) / STEPS;
        rings[i] = {out * distance, i == STEPS ? 0.0f : 0.5f * std::erfc(distance / (shapes::GLOW_BLUR * 1.41421356f))};
    }
    size_t first = mesh.vertices.size();
    AddRings(mesh, points, true, rings, ui::MakeColour(0x8BE31F), 1.15f);
    // It has the fada's own colours, as a blur of it does.
    for (size_t i = first; i < mesh.vertices.size(); i++) {
        Vertex &vertex = mesh.vertices[i];
        float y = std::clamp(vertex.position.y, shapes::GREEN_TOP, shapes::GREEN_BOTTOM);
        Colour colour = ColourAt(GREEN_FILL, y, y);
        vertex.colour = {colour.r, colour.g, colour.b, vertex.colour.a};
    }
}

void DrawMesh(Mesh &mesh, float x, float y, float alpha)
{
    if (mesh.vertices.empty() || alpha <= 0)
        return;
    mesh.shown = mesh.vertices;
    for (Vertex &vertex : mesh.shown) {
        vertex.position.x += x;
        vertex.position.y += y;
        vertex.colour.a *= alpha;
    }
    canvas::DrawGeometry(nullptr, mesh.shown.data(), static_cast<int>(mesh.shown.size()), mesh.indexes.data(), static_cast<int>(mesh.indexes.size()),
                         canvas::Blend::BLEND);
}

float Share(float time, float from, float length)
{
    return ui::SmoothStep(std::clamp((time - from) / length, 0.0f, 1.0f));
}

}  // namespace

void Open()
{
    state = State{};
    Point scale = canvas::GetPixelsPerLogicalUnit();
    state.pixel = 1 / std::max(std::min(scale.x, scale.y), 0.1f);
    Colour outline = ui::MakeColour(0x8BE31F, 0.8f);
    for (const shapes::Group &group : shapes::GROUPS) {
        std::span<const shapes::Line> lines(shapes::LINES + group.first, group.count);
        switch (group.part) {
        case shapes::Part::LETTER:
            Fill(state.letters, lines, METAL_FILL);
            Stroke(state.letters, lines, shapes::OUTLINE_WIDTH, outline);
            break;
        case shapes::Part::ACCENT:
            Fill(state.metalFadas, lines, METAL_FILL);
            Stroke(state.metalFadas, lines, shapes::OUTLINE_WIDTH, outline);
            Fill(state.greenFadas, lines, GREEN_FILL);
            Stroke(state.greenFadas, lines, shapes::OUTLINE_WIDTH, ui::MakeColour(0x0B1F04));
            AddCloseGlow(state.glow, PointsOf(lines[0]));
            break;
        case shapes::Part::TAGLINE: Stroke(state.letters, lines, shapes::TAGLINE_WIDTH, ui::MakeColour(0xC9E6B2)); break;
        case shapes::Part::BRACKETS: Stroke(state.letters, lines, shapes::BRACKET_WIDTH, ui::MakeColour(0x8BE31F)); break;
        }
    }
    for (const shapes::Point &centre : shapes::HALOS)
        AddHalo(state.glow, At(centre));
}

void Draw(float x, float y, bool steady)
{
    float now = ui::GetTime();
    if (state.start < 0)
        state.start = now;
    float light = Share(now - state.start, LIGHT_START, LIGHT_TIME);
    if (!steady && light >= 1)
        state.phase += PULSE_SPEED * std::min(ui::GetFrameSeconds(), 0.1f);
    float pulse = 1 - PULSE_DEPTH * (0.5f - 0.5f * std::cos(state.phase));
    float letters = Share(now - state.start, 0, LETTERS_TIME);
    DrawMesh(state.glow, x, y, light * pulse);
    DrawMesh(state.letters, x, y, letters);
    if (light < 1)
        DrawMesh(state.metalFadas, x, y, letters);
    DrawMesh(state.greenFadas, x, y, light);
}

}  // namespace omos::logo
