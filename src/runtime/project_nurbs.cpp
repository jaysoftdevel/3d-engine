#include "project_nurbs.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <istream>

namespace jsd::project {
namespace {
constexpr unsigned maxDegree = 5;
constexpr size_t maxVertices = 3000000;
constexpr size_t maxFaces = 2000000;

template<class T>
void read(std::istream &input, std::span<T> data) {
    if (!input.read(reinterpret_cast<char *>(data.data()), std::streamsize(data.size_bytes()))) {
        throw std::runtime_error("Truncated NURBS asset");
    }
}

template<class T>
T read(std::istream &input) {
    T value{};
    read<T>(input, std::span<T>(&value, 1));
    return value;
}

using Coefficients = std::array<double, maxDegree+1>;

struct Basis {
    unsigned first{};
    Coefficients values{}, slopes{};
};

struct Axis {
    unsigned count, degree;
    std::vector<float> knots;

    Axis(std::istream &input, unsigned size, unsigned order) : count(size), degree(order) {
        if (degree < 1 || degree > maxDegree || count <= degree || count > 2048) {
            throw std::runtime_error("Invalid NURBS degree or control count");
        }
        knots.resize(count+degree+1);
        read<float>(input, knots);
        for (auto k : knots) {
            if (!std::isfinite(k)) {
                throw std::runtime_error("Nonfinite NURBS knot");
            }
        }
        if (!std::is_sorted(knots.begin(), knots.end()) || knots[degree] >= knots[count]) {
            throw std::runtime_error("Invalid NURBS knot interval");
        }
    }

    Coefficients evaluate(unsigned span, unsigned order, double parameter) const {
        Coefficients values{}, left{}, right{};
        values[0] = 1.;
        for (unsigned step = 1; step <= order; ++step) {
            left[step] = parameter-knots[span+1-step];
            right[step] = knots[span+step]-parameter;
            double saved = 0.;
            for (unsigned r = 0; r < step; ++r) {
                const double width = right[r+1]+left[step-r];
                const double amount = width > 0. ? values[r]/width : 0.;
                values[r] = saved+right[r+1]*amount;
                saved = left[step-r]*amount;
            }
            values[step] = saved;
        }
        return values;
    }

    Basis basis(float value) const {
        const auto first = knots.begin()+degree;
        const auto last = knots.begin()+count;
        if (!std::isfinite(value) || value < *first-1.e-6f || value > *last+1.e-6f) {
            throw std::runtime_error("NURBS trim sample outside the knot domain");
        }
        const double parameter = std::clamp(value, *first, *last);
        const unsigned span = unsigned(std::upper_bound(first, last, parameter)-knots.begin()-1);
        const auto lower = evaluate(span, degree-1, parameter);
        Basis result{span-degree, evaluate(span, degree, parameter), {}};
        for (unsigned j = 0; j <= degree; ++j) {
            const auto i = result.first+j;
            const double a = knots[i+degree]-knots[i];
            const double b = knots[i+degree+1]-knots[i+1];
            if (j > 0 && a > 0.) result.slopes[j] += degree*lower[j-1]/a;
            if (j < degree && b > 0.) result.slopes[j] -= degree*lower[j]/b;
        }
        return result;
    }
};

using Point = std::array<float, 4>;
using Sample = std::array<float, 2>;
using Triangle = std::array<uint32_t, 3>;

Vertex vertexAt(const Axis &u, const Axis &v, std::span<const Point> poles, Sample sample) {
    const auto bu = u.basis(sample[0]);
    const auto bv = v.basis(sample[1]);
    std::array<double, 4> p{}, du{}, dv{};
    for (unsigned i = 0; i <= u.degree; ++i) {
        for (unsigned j = 0; j <= v.degree; ++j) {
            const auto &pole = poles[(bu.first+i)*v.count+bv.first+j];
            const double w = pole[3];
            const double b = bu.values[i]*bv.values[j]*w;
            const double x = bu.slopes[i]*bv.values[j]*w;
            const double y = bu.values[i]*bv.slopes[j]*w;
            for (unsigned c = 0; c < 4; ++c) {
                const double h = c < 3 ? pole[c] : 1.;
                p[c] += b*h;
                du[c] += x*h;
                dv[c] += y*h;
            }
        }
    }
    if (p[3] <= 0.) throw std::runtime_error("Invalid rational surface weight");
    V3 position{float(p[0]/p[3]), float(p[1]/p[3]), float(p[2]/p[3])};
    auto tangent = [&](const auto &d) {
        return V3{float((d[0]-p[0]/p[3]*d[3])/p[3]),
                  float((d[1]-p[1]/p[3]*d[3])/p[3]),
                  float((d[2]-p[2]/p[3]*d[3])/p[3])};
    };
    const auto cross = rf::cross(tangent(du), tangent(dv));
    const float length = rf::length(cross);
    auto normal = length > 1.e-10f ? cross/length : V3{};
    return {position, {position.z, position.y}, {1,1,1,1}, normal};
}

void readPatch(std::istream &input, Mesh &mesh) {
    const auto [nu, nv, pu, pv, vertices, faces, anchors, material] =
        read<std::array<uint32_t,8>>(input);
    const unsigned start = unsigned(mesh.vertices.size());
    if (vertices < 3 || faces == 0 || anchors > vertices || material >= 4096 ||
        size_t(nu)*nv > 250000 || vertices > maxVertices-start || faces > maxFaces-mesh.faces.size()) {
        throw std::runtime_error("NURBS patch exceeds the geometry limits");
    }
    const Axis u(input, nu, pu);
    const Axis v(input, nv, pv);
    std::vector<Point> poles(size_t(nu)*nv);
    read<Point>(input, poles);
    for (const auto &pole : poles) {
        if (!std::isfinite(pole[0]) || !std::isfinite(pole[1]) || !std::isfinite(pole[2]) ||
            std::abs(pole[0]) > 1.e6f || std::abs(pole[1]) > 1.e6f || std::abs(pole[2]) > 1.e6f ||
            !std::isfinite(pole[3]) || pole[3] < 1.e-5f || pole[3] > 1.e5f) {
            throw std::runtime_error("Invalid NURBS control point");
        }
    }
    std::vector<Sample> samples(vertices);
    read<Sample>(input, samples);
    mesh.vertices.reserve(start+vertices);
    for (auto sample : samples) mesh.vertices.push_back(vertexAt(u, v, poles, sample));
    std::vector<Triangle> triangles(faces);
    read<Triangle>(input, triangles);
    for (unsigned i = 0; i < anchors; ++i) {
        const auto index = read<uint32_t>(input);
        const auto p = read<std::array<float,3>>(input);
        if (index >= vertices || !std::isfinite(p[0]) || !std::isfinite(p[1]) || !std::isfinite(p[2]) ||
            std::abs(p[0]) > 1.e6f || std::abs(p[1]) > 1.e6f || std::abs(p[2]) > 1.e6f) {
            throw std::runtime_error("Invalid NURBS boundary sample");
        }
        auto &vertex = mesh.vertices[start+index];
        vertex.position = {p[0],p[1],p[2]};
        vertex.uv = {p[2],p[1]};
    }
    std::vector<V3> orientation(vertices);
    mesh.faces.reserve(mesh.faces.size()+faces);
    for (const auto &[a, b, c] : triangles) {
        if (a >= vertices || b >= vertices || c >= vertices || a == b || a == c || b == c) {
            throw std::runtime_error("Invalid NURBS trim triangle");
        }
        const auto p = mesh.vertices[start+a].position;
        const auto q = mesh.vertices[start+b].position;
        const auto r = mesh.vertices[start+c].position;
        const auto cross = rf::cross(q-p, r-p);
        if (rf::dot(cross,cross) > 1.e-20f) {
            orientation[a] += cross;
            orientation[b] += cross;
            orientation[c] += cross;
            mesh.faces.push_back({{start+a,start+b,start+c},material});
        }
    }
    for (unsigned i = 0; i < vertices; ++i) {
        auto &normal = mesh.vertices[start+i].normal;
        if (rf::dot(normal, normal) < .5f) {
            normal = rf::length(orientation[i]) > 1.e-10f ?
                rf::normalized(orientation[i]) : V3{0,1,0};
        } else if (rf::dot(normal, orientation[i]) < 0.f) {
            normal = normal*-1.f;
        }
    }
}
}

std::shared_ptr<Mesh> readNurbsSurface(std::istream &input) {
    const auto [version, patches] = read<std::array<uint32_t,2>>(input);
    if (version != 1 || patches == 0 || patches > 4096) {
        throw std::runtime_error("Unsupported NURBS asset header");
    }
    auto mesh = std::make_shared<Mesh>();
    mesh->smooth = true;
    for (unsigned i = 0; i < patches; ++i) readPatch(input, *mesh);
    if (mesh->faces.empty() || input.peek() != std::char_traits<char>::eof()) {
        throw std::runtime_error("Invalid NURBS asset extent");
    }
    return mesh;
}
}
