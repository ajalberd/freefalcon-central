#pragma once
// FF6 CJ L1 only. Add geometry to the temporary upload, never the database.
// All disk offsets are little-endian. No dependency on host pointer size or packing.
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace CockpitMesh
{
using Bytes = std::vector<unsigned char>;
using Word = uint32_t;
struct Vertex { float x,y,z,nx,ny,nz; Word rgba, spec; float u,v; };
static_assert(sizeof(Vertex) == 40, "DXL layout");

template<class T> inline T read(const unsigned char *p)
{
    T v;
    memcpy(&v, p, sizeof v);
    return v;
}
template<class T> inline void put(Bytes &b, size_t offset, T v)
{
    memcpy(b.data() + offset, &v, sizeof v);
}
template<class T> inline void append(Bytes &b, T v)
{
    size_t pos = b.size();
    b.resize(pos + sizeof v);
    put(b, pos, v);
}

struct Lathe
{
    Bytes nodes, vertices;
    Word nodeId = 1158;
    // Two shallow bevels around each readout, following the actual slanted glass.
    // Four independent faces per bevel keep a crisp normal at each corner.
    struct Point
    {
        float x,y,z;
        Point operator+(Point v) const { return {x+v.x,y+v.y,z+v.z}; }
        Point operator-(Point v) const { return {x-v.x,y-v.y,z-v.z}; }
        Point operator*(float k) const { return {x*k,y*k,z*k}; }
        Point unit() const { return *this * (1.f/sqrtf(x*x+y*y+z*z)); }
        Point cross(Point v) const { return {y*v.z-z*v.y,z*v.x-x*v.z,x*v.y-y*v.x}; }
    };
    void bezel(Point origin, Point right, Point bottom)
    {
        const auto start = nodes.size();
        nodes.resize(start+56,0);
        put(nodes,start+4,nodeId++);
        put(nodes,start+8,1u);
        put(nodes,start+12,0x300au);
        put(nodes,start+20,40u);
        put(nodes,start+24,4u);
        put(nodes,start+32,32.f);
        put(nodes,start+36,0xffffffffu);
        put(nodes,start+52,0xff424242u);
        const Point u=(right-origin).unit(), v=(bottom-origin).unit(), normal=v.cross(u).unit();
        const Point edge[] = {origin,right,right+bottom-origin,bottom};
        const Point direction[] = {(u+v)*-1, u-v, u+v, v-u};
        const float width[] = {0,.035f,.085f}, height[] = {.008f,.066f,.012f};
        auto corner = [&](int i,int band) {
            return (edge[i]+direction[i]*width[band]+normal*height[band])*(1.f/10.35f);
        };
        for (int j=0;j<2;++j)
        for (int i=0;i<4;++i)
        {
            const int k=(i+1)%4;
            const Point a=corner(i,j), b=corner(k,j), c=corner(i,j+1), d=corner(k,j+1);
            const Point n=(b-a).cross(c-a).unit();
            const int first=63258+int(vertices.size()/40);
            for (auto p : {a,b,c,d})
                append(vertices,Vertex{p.x,p.y,p.z,n.x,n.y,n.z,
                    j ? 0xff33353au : 0xff4e5054u,0xff080808u,0,0});
            for (int id : {0,1,2,1,3,2}) append(nodes,uint16_t(first+id));
        }
        put(nodes,start,Word(nodes.size()-start));
        put(nodes,start+16,Word((nodes.size()-start-56)/2));
    }

    // First two controls are along the instrument normal. The rollers turn about Y.
    // Geometry is authored in local click-table units (569 per foot).
    void control(int index, float x, float y, float z)
    {
        const bool roller = index >= 2;
        const float a = roller ? 0.f : 0.642788f, b = roller ? 0.f : 0.766044f;
        const float rotation[16] = {
            a, roller ? 1.f : 0.f, b, 0,
            roller ? -1.f : 0.f, roller ? 0.f : 1.f, 0, 0,
            -b, 0, roller ? 1.f : a, 0, 0, 0, 0, 1};
        const auto start = nodes.size();
        nodes.resize(start + 132, 0);
        put(nodes,start,132u);
        put(nodes,start+4,nodeId++);
        put(nodes,start+8,4u); // DX_DOF
        put(nodes,start+16,1u); // ROTATE
        put(nodes,start+20,90+index);
        memcpy(nodes.data()+start+56,rotation,sizeof rotation);
        put(nodes,start+120,x/569);
        put(nodes,start+124,y/569);
        put(nodes,start+128,z/569);

        const auto surface = nodes.size();
        nodes.resize(surface+56,0);
        put(nodes,surface+4,nodeId++);
        put(nodes,surface+8,1u);
        put(nodes,surface+12,0x300au); // lit, vertex colour
        put(nodes,surface+20,40u);
        put(nodes,surface+24,4u); // triangle list
        put(nodes,surface+32,roller ? 12.f : 24.f);
        put(nodes,surface+36,0xffffffffu);
        put(nodes,surface+52,roller ? 0xff151515u : 0xff383838u);

        // Bevels, fluted sides, a light index stripe and dark end caps.
        const int segments = roller ? 48 : 40;
        const int base = 63258 + int(vertices.size()/40);
        const float w = roller ? 8.f : 0.f;
        const float r = roller ? 34.5f : 12.4f;
        const float along[] = {-w-1, -w-1, -w, roller ? w : 16.f,
                               roller ? w+1 : 17.f, roller ? w+1 : 17.f};
        const float radius[] = {0,r-1,r,r,r-1,0};
        const float axial[] = {-1,-.7071f,0,0,.7071f,1};
        for (int i=0;i<segments;++i)
        {
            const float theta = 6.2831853f*i/segments;
            const float c = cosf(theta), s = sinf(theta);
            const bool mark = roller ? (i%12 == 0) : (i == 0);
            for (int j=0;j<6;++j)
            {
                float rad = radius[j];
                if ((j==2 || j==3) && i%2) rad -= .72f;
                const float t = sqrtf(1-axial[j]*axial[j]);
                Word colour = mark && j>0 && j<4 ? 0xffe2ddbf :
                    j==1 || j==4 ? 0xff626467 : i%2 ? 0xff25262a : 0xff46474a;
                if (j==0 || j==5) colour = 0xff292a2d;
                append(vertices,Vertex{along[j]/569,rad*c/569,rad*s/569,
                                     axial[j],t*c,t*s,colour,0xff080808,0,0});
            }
            for (int j=0;j<5;++j)
            {
                int u=base+6*i+j, v=base+6*((i+1)%segments)+j;
                if (j!=0) for (int k : {u,v,u+1}) append(nodes,uint16_t(k));
                if (j!=4) for (int k : {v,v+1,u+1}) append(nodes,uint16_t(k));
            }
        }
        put(nodes,surface,Word(nodes.size()-surface));
        put(nodes,surface+16,Word((nodes.size()-surface-56)/2));
        put(nodes,start+12,Word(nodes.size()-start));
        append(nodes,12u);
        append(nodes,nodeId++);
        append(nodes,5u); // DX_ENDDOF
    }
};

inline bool enhance(const unsigned char *src, size_t size, bool detail, Bytes &out)
{
    if (size != 2953752 || read<Word>(src+4)!=4105) return false;
    Word fingerprint=2166136261u;
    for (size_t i=0;i<size;++i) fingerprint=(fingerprint^src[i])*16777619u;
    if (fingerprint!=0x4698eeadu) return false;

    Lathe model;
    if (detail)
    {
        model.bezel({16.580f,2.815f,4.210f},{16.578f,5.514f,4.219f},{16.322f,2.812f,5.159f});
        model.bezel({15.591f,9.536f,16.660f},{15.329f,11.996f,16.490f},{14.647f,9.504f,17.644f});
        model.control(0,775.93f,-56.76f,936.48f);
        model.control(1,776.02f,57.29f,936.40f);
        model.control(2,759.1f,-104.32f,239.45f);
        model.control(3,759.1f,-104.46f,314.17f);
        model.control(4,759.1f,102.95f,239.46f);
        model.control(5,759.1f,103.57f,313.89f);
    }
    constexpr size_t end=422700;
    const Word extra=Word(model.nodes.size()), pool=423432+extra;
    out.assign(src,src+end);
    out.reserve(size+extra+model.vertices.size());
    out.insert(out.end(),model.nodes.begin(),model.nodes.end());
    out.insert(out.end(),src+end,src+size);
    out.insert(out.end(),model.vertices.begin(),model.vertices.end());
    put(out,12,Word(out.size()));
    put(out,16,Word((out.size()-pool)/40));
    put(out,20,Word(out.size()-pool));
    put(out,24,pool);
    put(out,28,model.nodeId);
    put(out,68,Word(end+extra+12));
    put(out,end+extra+4,model.nodeId);

    // Original wheels are static strips. Keep their indices in place but collapse
    // the faces to zero area. The new knob caps sleeve the original knob shafts.
    if (detail) memset(out.data()+40544+56+16715*6,0,72*6);
    for (size_t n=120;n<end;n+=read<Word>(src+n))
    {
        if (read<Word>(src+n+8)!=1) continue;
        const auto texture=read<Word>(src+n+36);
        const auto flags=read<Word>(src+n+12);
        const bool panel=texture==6;
        if (panel || (flags==0x300a && read<Word>(src+n+52)==0xffffffffu))
        {
            // Painted main panel, molded switches, and coloured plastic.
            put(out,n+32,panel ? (n==40544 ? 9.f : 16.f) : 22.f);
            put(out,n+52,panel ? (n==40544 ? 0xff101010u : 0xff202020u) : 0xff303030u);
        }
        if (n!=40544 && n!=335044 && n!=335748) continue;
        for (Word i=0;i<read<Word>(src+n+16);i+=3)
        {
            size_t uv[3];
            bool broken=false;
            for (int j=0;j<3;++j)
            {
                uv[j]=pool+40*read<uint16_t>(src+n+56+2*(i+j))+32;
                for (int k=0;k<2;++k)
                {
                    float value=read<float>(src+uv[j]-extra+4*k);
                    if (!(fabsf(value)<=10000.f)) broken=true;
                }
            }
            // Sample a flat gray patch of the 912 atlas. Preserve intentional tiling.
            if (broken) for (auto p:uv)
            {
                put(out,p,20.f/2048);
                put(out,p+4,20.f/2048);
            }
        }
    }
    return true;
}
}
