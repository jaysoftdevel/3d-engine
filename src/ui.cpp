#include "internal.hpp"
#include <cctype>
#include <unordered_map>
namespace rf::gfx {
void Renderer::rect(float x, float y, float w, float h, Color c) {
    UiVertex a{x, y, c}, b{x + w, y, c}, d{x, y + h, c}, e{x + w, y + h, c};
    impl->ui.insert(impl->ui.end(), {a, b, e, a, e, d});
}
void Renderer::convexPolygon(std::span<const std::array<float,2>> points,Color color) {
    if (points.size()<3) return;
    const auto vertex=[color](const auto& point) { return UiVertex{point[0],point[1],color}; };
    const auto first=vertex(points.front());
    for (std::size_t i=2;i<points.size();++i)
        impl->ui.insert(impl->ui.end(),{first,vertex(points[i-1]),vertex(points[i])});
}
void Renderer::roundedRect(float x,float y,float w,float h,float radius,Color color) {
    if (w<=0.f || h<=0.f || color.a<=0.f) return;
    const float r=std::min(radius,std::min(w,h)*.5f);
    if (r<.55f) {
        rect(x,y,w,h,color);
        return;
    }
    const float feather=std::min(.85f,r*.55f);
    const int segments=std::clamp(int(std::ceil(std::sqrt(r)*1.36f)),4,16);
    const std::array<V3,4> corners{{{x+w-r,y+r,0},{x+w-r,y+h-r,0},{x+r,y+h-r,0},{x+r,y+r,0}}};
    const auto point=[&](int index,float inset,Color tint) {
        const auto center=corners[std::size_t(index/(segments+1))];
        const float angle=(float(index/(segments+1))-1.f+float(index%(segments+1))/float(segments))*pi*.5f;
        return UiVertex{center.x+(r-inset)*std::cos(angle),center.y+(r-inset)*std::sin(angle),tint};
    };
    auto& vertices=impl->ui;
    const UiVertex center{x+w*.5f,y+h*.5f,color};
    auto edge=color;
    edge.a=0;
    const int count=4*(segments+1);
    auto outer=point(0,0,edge),inner=point(0,feather,color);
    for (int i=1;i<=count;++i) {
        const auto a=point(i%count,0,edge),b=point(i%count,feather,color);
        vertices.insert(vertices.end(),{center,inner,b,inner,outer,a,inner,a,b});
        outer=a;
        inner=b;
    }
}
void Renderer::line(float x1, float y1, float x2, float y2, Color c, float thickness) {
    float dx = x2 - x1, dy = y2 - y1, len = std::hypot(dx, dy);
    if (len < .01f)
        return;
    float nx = -dy / len * thickness * .5f, ny = dx / len * thickness * .5f;
    impl->ui.insert(impl->ui.end(), {{x1 + nx, y1 + ny, c},
                                     {x2 + nx, y2 + ny, c},
                                     {x2 - nx, y2 - ny, c},
                                     {x1 + nx, y1 + ny, c},
                                     {x2 - nx, y2 - ny, c},
                                     {x1 - nx, y1 - ny, c}});
}
void Renderer::arc(float x,float y,float radius,float first,float last,float thickness,Color from,Color to) {
    if (!std::isfinite(radius) || !std::isfinite(thickness) || !std::isfinite(first) || !std::isfinite(last) ||
        radius<=0.f || thickness<=0.f || last<=first) return;
    const float sweep=std::min(last-first,2.f*pi);
    const float inner=std::max(0.f,radius-thickness*.5f),outer=radius+thickness*.5f;
    const int steps=std::max(1,int(std::ceil(std::min(sweep*radius/4.8f,256.f))));
    const float feather=std::min(.70f,thickness*.28f);
    const auto section=[&](int i) {
        const float t=float(i)/float(steps),angle=first+sweep*t;
        const float c=std::cos(angle),s=std::sin(angle);
        const Color fill{mix(from.r,to.r,t),mix(from.g,to.g,t),mix(from.b,to.b,t),mix(from.a,to.a,t)};
        const Color edge{fill.r,fill.g,fill.b,0.f};
        return std::array<UiVertex,4>{{
            {x+c*outer,y+s*outer,edge}, {x+c*(outer-feather),y+s*(outer-feather),fill},
            {x+c*(inner+feather),y+s*(inner+feather),fill}, {x+c*inner,y+s*inner,edge}}};
    };
    auto previous=section(0);
    for (int i=1;i<=steps;++i) {
        auto next=section(i);
        for (std::size_t j=0;j+1<previous.size();++j)
            impl->ui.insert(impl->ui.end(),{previous[j],next[j],next[j+1],previous[j],next[j+1],previous[j+1]});
        previous=next;
    }
}
void Renderer::text(float x, float y, std::string_view value, float scale, Color color) {
    static const std::unordered_map<char, std::array<unsigned char, 7>> glyph = {
        {'A', {14, 17, 17, 31, 17, 17, 17}}, {'B', {30, 17, 17, 30, 17, 17, 30}},
        {'C', {14, 17, 16, 16, 16, 17, 14}}, {'D', {30, 17, 17, 17, 17, 17, 30}},
        {'E', {31, 16, 16, 30, 16, 16, 31}}, {'F', {31, 16, 16, 30, 16, 16, 16}},
        {'G', {14, 17, 16, 23, 17, 17, 15}}, {'H', {17, 17, 17, 31, 17, 17, 17}},
        {'I', {14, 4, 4, 4, 4, 4, 14}},      {'J', {7, 2, 2, 2, 2, 18, 12}},
        {'K', {17, 18, 20, 24, 20, 18, 17}}, {'L', {16, 16, 16, 16, 16, 16, 31}},
        {'M', {17, 27, 21, 21, 17, 17, 17}}, {'N', {17, 25, 21, 19, 17, 17, 17}},
        {'O', {14, 17, 17, 17, 17, 17, 14}}, {'P', {30, 17, 17, 30, 16, 16, 16}},
        {'Q', {14, 17, 17, 17, 21, 18, 13}}, {'R', {30, 17, 17, 30, 20, 18, 17}},
        {'S', {15, 16, 16, 14, 1, 1, 30}},   {'T', {31, 4, 4, 4, 4, 4, 4}},
        {'U', {17, 17, 17, 17, 17, 17, 14}}, {'V', {17, 17, 17, 17, 17, 10, 4}},
        {'W', {17, 17, 17, 21, 21, 21, 10}}, {'X', {17, 17, 10, 4, 10, 17, 17}},
        {'Y', {17, 17, 10, 4, 4, 4, 4}},     {'Z', {31, 1, 2, 4, 8, 16, 31}},
        {'0', {14, 17, 19, 21, 25, 17, 14}}, {'1', {4, 12, 4, 4, 4, 4, 14}},
        {'2', {14, 17, 1, 2, 4, 8, 31}},     {'3', {30, 1, 1, 14, 1, 1, 30}},
        {'4', {2, 6, 10, 18, 31, 2, 2}},     {'5', {31, 16, 16, 30, 1, 1, 30}},
        {'6', {14, 16, 16, 30, 17, 17, 14}}, {'7', {31, 1, 2, 4, 8, 8, 8}},
        {'8', {14, 17, 17, 14, 17, 17, 14}}, {'9', {14, 17, 17, 15, 1, 1, 14}},
        {'.', {0, 0, 0, 0, 0, 12, 12}},      {',', {0, 0, 0, 0, 4, 4, 8}},
        {':', {0, 12, 12, 0, 12, 12, 0}},    {'-', {0, 0, 0, 31, 0, 0, 0}},
        {'+', {0, 4, 4, 31, 4, 4, 0}},       {'/', {1, 2, 2, 4, 8, 8, 16}},
        {'(', {2, 4, 8, 8, 8, 4, 2}},        {')', {8, 4, 2, 2, 2, 4, 8}},
        {'[', {14, 8, 8, 8, 8, 8, 14}},      {']', {14, 2, 2, 2, 2, 2, 14}},
        {'=', {0, 0, 31, 0, 31, 0, 0}},      {'>', {16, 8, 4, 2, 4, 8, 16}},
        {'<', {1, 2, 4, 8, 4, 2, 1}},        {'%', {17, 2, 4, 4, 8, 16, 17}},
        {'!', {4, 4, 4, 4, 4, 0, 4}},        {'?', {14, 17, 1, 2, 4, 0, 4}},
        {'_', {0, 0, 0, 0, 0, 0, 31}},       {'|', {4, 4, 4, 4, 4, 4, 4}}};
    float start = x;
    for (char raw : value) {
        char c = std::toupper(static_cast<unsigned char>(raw));
        if (c == '\n') {
            x = start;
            y += scale * 10;
            continue;
        }
        auto it = glyph.find(c);
        if (it != glyph.end())
            for (int row = 0; row < 7; row++)
                for (int col = 0; col < 5; col++)
                    if (it->second[row] & (1 << (4 - col)))
                        rect(x + col * scale, y + row * scale, scale, scale, color);
        x += scale * 6;
    }
}

} // namespace rf::gfx
