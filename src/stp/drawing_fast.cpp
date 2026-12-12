#include "drawing_geometry.h"
#include "drawing_projection_common.h"
#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_Copy.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <BRep_Tool.hxx>
#include <GCPnts_QuasiUniformDeflection.hxx>
#include <Poly_Connect.hxx>
#include <Prs3d.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopTools_IndexedDataMapOfShapeListOfShape.hxx>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <unordered_map>

namespace Stp {
namespace {
using Triangle = std::array<int,3>;
struct MeshEdge {int a,b,left,right; bool feature;};
struct Mesh {
    std::vector<gp_XYZ> points;
    std::vector<Triangle> triangles;
    std::vector<MeshEdge> edges;
    Bnd_Box bounds;
};
struct EdgeKey {
    std::array<long long,6> coords;
    bool operator==(const EdgeKey& other) const {return coords==other.coords;}
};
struct EdgeHash {
    size_t operator()(const EdgeKey& key) const {
        size_t h=0;
        for(const auto n:key.coords) h=(h*1000003)^std::hash<long long>{}(n);
        return h;
    }
};

void addWires(const TopoDS_Shape& shape,double deflection,const std::atomic_bool& cancel,Mesh& mesh,
              TopAbs_ShapeEnum avoid=TopAbs_FACE)
{
    // Edges outside faces cover genuine wireframe parts and free wires of mixed shapes.
    for(TopExp_Explorer ex(shape,TopAbs_EDGE,avoid);ex.More();ex.Next()) {
        Projection::checkCancel(cancel);
        const auto edge=TopoDS::Edge(ex.Current());
        if(BRep_Tool::Degenerated(edge)) continue;
        BRepAdaptor_Curve curve(edge);
        const double a=curve.FirstParameter(), b=curve.LastParameter();
        if(!std::isfinite(a)||!std::isfinite(b)||b<=a) continue;
        int last=-1;
        const auto add=[&](const gp_Pnt& p) {
            const int next=int(mesh.points.size());
            mesh.points.push_back(p.XYZ());mesh.bounds.Add(p);
            if(last>=0)mesh.edges.push_back({last,next,-1,-1,true});
            last=next;
        };
        if(curve.GetType()==GeomAbs_Line) {add(curve.Value(a));add(curve.Value(b));}
        else {
            GCPnts_QuasiUniformDeflection points(curve,deflection,a,b,GeomAbs_C0);
            if(points.IsDone())for(int i=1;i<=points.NbPoints();++i)add(points.Value(i));
        }
    }
}

Mesh buildMesh(const TopoDS_Shape& source,const std::atomic_bool& cancel)
{
    Mesh result;
    TopoDS_Shape shape=source;
    Bnd_Box bounds;BRepBndLib::Add(shape,bounds);
    if(bounds.IsVoid()||bounds.IsOpen())return result;
    const double size=std::sqrt(bounds.SquareExtent());
    // Mesh preparation normally happened on STEP open. Non-GUI callers may
    // supply unmeshed exact geometry; never modify triangulations on the source.
    bool hasFaces=false, hasMesh=false;
    for(TopExp_Explorer ex(shape,TopAbs_FACE);ex.More();ex.Next()) {
        hasFaces=true;
        TopLoc_Location loc;
        if(!BRep_Tool::Triangulation(TopoDS::Face(ex.Current()),loc).IsNull()){hasMesh=true;break;}
    }
    if(hasFaces && !hasMesh) {
        Projection::checkCancel(cancel);
        shape=BRepBuilderAPI_Copy(source,false,false).Shape();
        BRepMesh_IncrementalMesh mesher(shape,std::max(1.e-6,Prs3d::GetDeflection(bounds,.001,.1)),false,.35);
    }
    const gp_XYZ origin=bounds.CornerMin().XYZ();
    const double cell=std::max(1.e-8,size*1.e-10);
    std::unordered_map<EdgeKey,int,EdgeHash> boundaries;
    std::vector<gp_XYZ> normals;
    const auto edgeKey=[&](int a,int b) {
        const auto item=[&](int i) {
            const auto p=(result.points[i]-origin)/cell;
            return std::array<long long,3>{std::llround(p.X()),std::llround(p.Y()),std::llround(p.Z())};
        };
        auto x=item(a),y=item(b);if(y<x)std::swap(x,y);
        return EdgeKey{{x[0],x[1],x[2],y[0],y[1],y[2]}};
    };
    for(TopExp_Explorer ex(shape,TopAbs_FACE);ex.More();ex.Next()) {
        Projection::checkCancel(cancel);
        const auto face=TopoDS::Face(ex.Current());
        TopLoc_Location loc;const auto tri=BRep_Tool::Triangulation(face,loc);
        if(tri.IsNull()) {
            // Some imported degenerate or invalid faces have no display mesh
            // even after meshing. Preserve their CAD boundaries in the preview.
            addWires(face,std::max(1.e-7,size*1.e-4),cancel,result,TopAbs_SHAPE);
            continue;
        }
        const int start=int(result.points.size()),first=int(result.triangles.size());
        for(int i=1;i<=tri->NbNodes();++i) {
            const auto p=tri->Node(i).Transformed(loc.Transformation());
            result.points.push_back(p.XYZ());result.bounds.Add(p);
        }
        const bool planar=BRepAdaptor_Surface(face).GetType()==GeomAbs_Plane;
        Poly_Connect adjacency(tri);
        for(int t=1;t<=tri->NbTriangles();++t) {
            if((t&4095)==0)Projection::checkCancel(cancel);
            Triangle nodes,neighbors;
            tri->Triangle(t).Get(nodes[0],nodes[1],nodes[2]);
            adjacency.Triangles(t,neighbors[0],neighbors[1],neighbors[2]);
            for(int& node:nodes)node+=start-1;
            auto oriented=nodes;
            if(face.Orientation()==TopAbs_REVERSED)std::swap(oriented[1],oriented[2]);
            const int triId=int(result.triangles.size());
            result.triangles.push_back(oriented);
            auto normal=(result.points[oriented[1]]-result.points[oriented[0]]).Crossed(result.points[oriented[2]]-result.points[oriented[0]]);
            const double norm=normal.Modulus();if(norm>0)normal/=norm;
            normals.push_back(normal);
            for(int k=0;k<3;++k) {
                const int a=nodes[k],b=nodes[(k+1)%3],n=neighbors[k];
                if(n>0) {
                    // A mesh diagonal is drawn only when it separates front-
                    // and back-facing triangles on a curved surface.
                    if(!planar && n>t)result.edges.push_back({a,b,triId,first+n-1,false});
                    continue;
                }
                auto [it,added]=boundaries.emplace(edgeKey(a,b),int(result.edges.size()));
                if(added)result.edges.push_back({a,b,triId,-1,true});
                else {
                    auto& edge=result.edges[it->second];
                    edge.right=triId;
                    edge.feature=normals.at(edge.left).Dot(normal)<.97;
                }
            }
        }
    }
    addWires(shape,std::max(1.e-7,size*1.e-4),cancel,result);
    return result;
}

struct Camera {
    gp_XYZ u,v,w,offset;
    Camera(const gp_Ax2& frame,const gp_Trsf& transform)
    {
        const auto m=transform.VectorialPart().Transposed();
        u=frame.XDirection().XYZ();v=frame.YDirection().XYZ()*(-1.);w=frame.Direction().XYZ();
        const auto t=transform.TranslationPart();
        offset={u.Dot(t),v.Dot(t),w.Dot(t)};
        u=m*u;v=m*v;w=m*w;
    }
    gp_XYZ apply(const gp_XYZ& p) const {
        return {p.Dot(u)+offset.X(),p.Dot(v)+offset.Y(),p.Dot(w)+offset.Z()};
    }
};

// Depth samples are used only for quick line visibility. Every returned
// endpoint stays in projected model millimetres; exact export never uses pixels.
class DepthView {
public:
    explicit DepthView(const Bnd_Box& box)
    {
        const auto a=box.CornerMin(),b=box.CornerMax();
        const double span=std::max({b.X()-a.X(),b.Y()-a.Y(),1.e-9});
        pitch=span/896.;x0=a.X()-2*pitch;y0=a.Y()-2*pitch;
        width=int(std::ceil((b.X()-a.X())/pitch))+5;
        height=int(std::ceil((b.Y()-a.Y())/pitch))+5;
        depth.assign(size_t(width*height),-std::numeric_limits<double>::infinity());
        owners.assign(depth.size(),-1);
        depthEpsilon=std::max(1.e-8,(b.Z()-a.Z())*1.e-8);
    }
    void triangle(const gp_XYZ& p,const gp_XYZ& q,const gp_XYZ& r) {
        const double ax=(p.X()-x0)/pitch,ay=(p.Y()-y0)/pitch;
        const double bx=(q.X()-x0)/pitch,by=(q.Y()-y0)/pitch;
        const double cx=(r.X()-x0)/pitch,cy=(r.Y()-y0)/pitch;
        const double dx1=bx-ax,dy1=by-ay,dx2=cx-ax,dy2=cy-ay,det=dx1*dy2-dy1*dx2;
        if(std::abs(det)<1.e-9)return;
        const int left=std::max(0,int(std::ceil(std::min({ax,bx,cx}))));
        const int right=std::min(width-1,int(std::floor(std::max({ax,bx,cx}))));
        const int top=std::max(0,int(std::ceil(std::min({ay,by,cy}))));
        const int bottom=std::min(height-1,int(std::floor(std::max({ay,by,cy}))));
        const double dz1=q.Z()-p.Z(),dz2=r.Z()-p.Z();
        const double du=dy2/det,dv=-dy1/det;
        const int winner=int(planes.size());
        bool stored=false;
        for(int y=top;y<=bottom;++y) {
            double u=((left-ax)*dy2-(y-ay)*dx2)/det, v=((y-ay)*dx1-(left-ax)*dy1)/det;
            auto id=size_t(y*width+left);
            for(int x=left;x<=right;++x,++id,u+=du,v+=dv)
                if(u>=-1.e-9 && v>=-1.e-9 && u+v<=1.+1.e-9) {
                    const double z=p.Z()+dz1*u+dz2*v;
                    if(z>depth[id]) {depth[id]=z;owners[id]=winner;stored=true;}
                }
        }
        if(stored)planes.push_back({ax,ay,dy2/det,-dx2/det,-dy1/det,dx1/det,p.Z(),dz1,dz2});
    }
    void emitLine(const gp_XYZ& a,const gp_XYZ& b,QVector<QPolygonF>& lines) const {
        const auto delta=b-a;
        const double length=std::max(std::abs(delta.X()),std::abs(delta.Y()))/pitch;
        if(length<.08)return;
        const int n=std::max(1,int(std::ceil(length)));
        const auto point=[&](double t){return QPointF(a.X()+t*delta.X(),a.Y()+t*delta.Y());};
        int first=-1;
        for(int i=0;i<n;++i) {
            const double t=(i+.5)/n;
            const double px=(a.X()+t*delta.X()-x0)/pitch,py=(a.Y()+t*delta.Y()-y0)/pitch;
            const int x=std::clamp(int(std::floor(px)),0,width-2);
            const int y=std::clamp(int(std::floor(py)),0,height-2);
            const int idx=y*width+x;
            const double z=a.Z()+t*delta.Z();
            bool visible=true;
            // Compare depth at the actual point on the line. A neighbouring
            // front triangle may slope away from its pixel-center depth or
            // may not cover this point at all (silhouettes, small holes).
            int previous=-1;
            for(int pixel:{idx,idx+1,idx+width,idx+width+1}) {
                const int id=owners[pixel];
                if(id<0 || id==previous)continue;
                previous=id;
                const auto& f=planes[id];
                const double u=(px-f.x)*f.ux+(py-f.y)*f.uy;
                const double v=(px-f.x)*f.vx+(py-f.y)*f.vy;
                if(u>=-1.e-8 && v>=-1.e-8 && u+v<=1.+1.e-8 && z+depthEpsilon<f.z+u*f.dzu+v*f.dzv) {
                    visible=false;break;
                }
            }
            if(visible && first<0)first=i;
            if(first>=0 && (!visible || i+1==n)) {
                const int end=visible?i+1:i;
                lines.append(QPolygonF{point(double(first)/n),point(double(end)/n)});
                first=-1;
            }
        }
    }
private:
    double pitch=1,x0=0,y0=0,depthEpsilon=0;
    int width=0,height=0;
    struct Plane {double x,y,ux,uy,vx,vy,z,dzu,dzv;};
    std::vector<Plane> planes;
    std::vector<double> depth;
    std::vector<int> owners;
};

} // namespace
DrawingViews makeFastDrawingViews(const ExportScene& scene,std::atomic_bool& cancel,const ProgressCallback& progress)
{
    if(!scene.document||scene.leaves.empty())throw std::runtime_error("出图范围内没有零件。");
    std::map<int,Mesh> definitions;
    struct Item {const Mesh* mesh;gp_Trsf transform;};
    std::vector<Item> items;
    for(int id:scene.leaves) {
        Projection::checkCancel(cancel);
        const int part=scene.document->occurrences.at(id).partIndex;
        auto [it,newPart]=definitions.try_emplace(part);
        const auto& shape=drawingShape(scene,part);
        if(shape.IsNull())continue;
        if(newPart)it->second=buildMesh(shape,cancel);
        if(!it->second.points.empty())items.push_back({&it->second,scene.world.at(id)});
    }
    if(items.empty())throw std::runtime_error("范围内没有可投影的几何。");
    DrawingViews views;
    for(int v=0;v<4;++v) {
        const auto& frame=Projection::frames()[v];
        Bnd_Box bounds;
        for(const auto& item:items) {
            const Camera camera(frame,item.transform);
            const auto a=item.mesh->bounds.CornerMin(),b=item.mesh->bounds.CornerMax();
            for(double x:{a.X(),b.X()})for(double y:{a.Y(),b.Y()})for(double z:{a.Z(),b.Z()})
                bounds.Add(gp_Pnt(camera.apply({x,y,z})));
        }
        DepthView depth(bounds);
        for(int pass=0;pass<2;++pass) {
            if(progress)progress(v*25+pass*12,QStringLiteral("快速预览 %1/4 · %2").arg(v+1).arg(pass?QStringLiteral("提取轮廓"):QStringLiteral("计算遮挡")));
            std::vector<gp_XYZ> points;
            std::vector<double> facing;
            for(const auto& item:items) {
                Projection::checkCancel(cancel);
                const auto& mesh=*item.mesh;
                const Camera camera(frame,item.transform);
                points.resize(mesh.points.size());
                std::transform(mesh.points.begin(),mesh.points.end(),points.begin(),[&](const auto& p){return camera.apply(p);});
                facing.resize(pass?mesh.triangles.size():0);
                for(size_t t=0;t<mesh.triangles.size();++t) {
                    if((t&2047)==0)Projection::checkCancel(cancel);
                    const auto& ids=mesh.triangles[t];
                    const auto& a=points[ids[0]];const auto& b=points[ids[1]];const auto& c=points[ids[2]];
                    if(!pass)depth.triangle(a,b,c);
                    else facing[t]=(b.X()-a.X())*(c.Y()-a.Y())-(c.X()-a.X())*(b.Y()-a.Y());
                }
                if(pass)for(size_t e=0;e<mesh.edges.size();++e) {
                    if((e&2047)==0)Projection::checkCancel(cancel);
                    const auto& edge=mesh.edges[e];
                    if(edge.feature || (edge.right>=0 && ((facing[edge.left]>0)!=(facing[edge.right]>0))))
                        depth.emitLine(points[edge.a],points[edge.b],views[v].visible);
                }
            }
        }
        Projection::normalize(views[v],std::sqrt(bounds.SquareExtent()),cancel);
    }
    if(progress)progress(100,QStringLiteral("快速四视图已生成"));
    return views;
}
} // namespace Stp
