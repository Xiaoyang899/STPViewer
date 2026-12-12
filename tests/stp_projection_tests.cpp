#include "drawing_geometry.h"
#include "drawing.h"
#include <BRepAdaptor_Curve.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRep_Builder.hxx>
#include <Geom_BezierCurve.hxx>
#include <Geom_BezierSurface.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <QCoreApplication>
#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>

using namespace Stp;
namespace {
void require(bool value,const char* message) {if(!value)throw std::runtime_error(message);}
ExportScene sceneOf(const std::vector<TopoDS_Shape>& parts,const std::vector<std::pair<int,gp_Vec>>& placements)
{
    auto doc=std::make_shared<CadDocument>();
    for(const auto& shape:parts) {
        PartDefinition p;p.shape=shape;doc->parts.push_back(p);
    }
    ExportScene scene;scene.document=doc;
    for(const auto& [part,offset]:placements) {
        const int id=int(doc->occurrences.size());
        Occurrence o;o.partIndex=part;doc->occurrences.push_back(o);
        gp_Trsf trsf;trsf.SetTranslation(offset);
        scene.world[id]=trsf;scene.leaves.push_back(id);scene.roots.push_back(id);
    }
    return scene;
}
bool insideBackBox(const QPolygonF& line)
{
    if(line.size()<2)return false;
    for(auto p:line) if(p.x()<1.98 || p.x()>8.02 || p.y()<-8.02 || p.y()>-1.98) return false;
    return true;
}

TopoDS_Face faceWithDistinctSpatialTrim()
{
    TColgp_Array2OfPnt poles(1,2,1,2);
    for(int u=1;u<=2;++u)for(int v=1;v<=2;++v)poles(u,v)=gp_Pnt(10*(u-1),10*(v-1),0);
    Handle(Geom_BezierSurface) surface=new Geom_BezierSurface(poles);
    auto face=BRepBuilderAPI_MakeFace(surface,0.,1.,0.,1.,1.e-7).Face();
    for(TopExp_Explorer it(face,TopAbs_EDGE);it.More();it.Next()) {
        const auto& edge=TopoDS::Edge(it.Current());
        BRepAdaptor_Curve curve(edge);
        const auto a=curve.Value(curve.FirstParameter()), b=curve.Value(curve.LastParameter());
        if(std::abs(a.X()-10.)>1.e-7 || std::abs(b.X()-10.)>1.e-7)continue;
        // Keep both endpoints and the original surface trim. Only the spatial
        // curve bows 0.006 mm, within the edge's sewing tolerance of 0.01 mm.
        TColgp_Array1OfPnt boundary(1,3);
        boundary(1)=a;boundary(2)=gp_Pnt(10.012,5.,0.);boundary(3)=b;
        BRep_Builder().UpdateEdge(edge,new Geom_BezierCurve(boundary),TopLoc_Location(),0.01);
        return face;
    }
    throw std::runtime_error("distinct spatial trim fixture missing its right edge");
}
}
int main(int argc,char** argv)
{
    QCoreApplication app(argc,argv);
    try {
        const auto front=BRepPrimAPI_MakeBox(12,2,12).Shape();
        const auto back=BRepPrimAPI_MakeBox(6,5,6).Shape();
        auto scene=sceneOf({front,back},{{0,{0,0,0}},{1,{2,13,2}},{1,{35,13,2}}});
        std::atomic_bool cancel=false;
        prepareDrawingScene(scene,cancel);
        const auto exact=makeDrawingViews(scene,cancel,{});
        const auto fast=makeFastDrawingViews(scene,cancel,{});
        for(const auto* views:{&fast,&exact}) {
            require(std::none_of((*views)[2].visible.begin(),(*views)[2].visible.end(),insideBackBox),"occluded box visible in front projection");
            require(std::any_of((*views)[2].visible.begin(),(*views)[2].visible.end(),[](const QPolygonF& p){return p.front().x()>34.;}),"separate projected group lost");
        }
        require(std::any_of(exact[2].hidden.begin(),exact[2].hidden.end(),insideBackBox),"other part no longer hides rear box");
        for(const auto& view:fast)require(view.hidden.empty(),"quick preview must not present estimated hidden lines");
        auto cube=sceneOf({front},{{0,{0,0,0}}});prepareDrawingScene(cube,cancel);
        const auto cubeFast=makeFastDrawingViews(cube,cancel,{});
        for(int view:{0,2,3}) {
            require(cubeFast[view].visible.size()==4,"cube orthographic outline must have four visible sides");
            for(const auto& p:cubeFast[view].visible)require(std::abs(p.front().x()-p.back().x())<1.e-7 ||
                std::abs(p.front().y()-p.back().y())<1.e-7,"mesh diagonal drawn");
        }
        // Depth-separated copies have precisely the same top projection. A
        // translated independent copy must still appear at its own location.
        auto copies=sceneOf({front},{{0,{0,0,0}},{0,{0,0,24}},{0,{30,0,0}}});
        const auto duplicateView=makeDrawingViewSubset(copies,cancel,{},1u);
        require(duplicateView[0].visible.size()==8 && duplicateView[0].hidden.empty(),
                "coaxial copy added projected ink or a translated square disappeared");
        require(duplicateView[1].visible.empty() && duplicateView[2].visible.empty() &&
                duplicateView[3].visible.empty(),"subset projected unrequested views");
        require(std::any_of(duplicateView[0].visible.begin(),duplicateView[0].visible.end(),
            [](const QPolygonF& line){return line.front().x()>=30.;}),"translated projection reused without offset");
        auto cylinder=sceneOf({BRepPrimAPI_MakeCylinder(4,15).Shape()},{{0,{0,0,0}}});
        const auto curved=makeFastDrawingViews(cylinder,cancel,{});
        require(curved[2].visible.size()>=4 && curved[2].visible.size()<100,"curved silhouette missing or tessellation cage exposed");
        auto wire=sceneOf({BRepBuilderAPI_MakeEdge(gp_Pnt(1,2,3),gp_Pnt(6,4,7)).Shape()},{{0,{0,0,0}}});
        const auto wireViews=makeFastDrawingViews(wire,cancel,{});
        for(const auto& view:wireViews)require(view.visible.size()==1,"wire-only part missing");
        auto longWire=sceneOf({BRepBuilderAPI_MakeEdge(gp_Pnt(3100,-800,120),gp_Pnt(203100,-780,150)).Shape()},
                              {{0,{422,110,-8}}});
        const auto wireExact=makeDrawingViewSubset(longWire,cancel,{},1u);
        require(wireExact[0].visible.size()==1 &&
                std::abs(wireExact[0].visible.front().boundingRect().width()-200000.)<1.e-5,
                "physical-bounds validation rejected a genuine long wire");
        const auto physicalTrim=sceneOf({faceWithDistinctSpatialTrim()},{{0,{0,0,0}}});
        const auto trimView=makeDrawingViewSubset(physicalTrim,cancel,{},1u);
        double furthestX=0.;
        for(const auto& line:trimView[0].visible)for(const auto& p:line)furthestX=std::max(furthestX,p.x());
        require(std::abs(furthestX-10.006)<0.0002,"source 3D trim's interior extremum missing from the exact view");
        for(auto method:{&makeFastDrawingViews,&makeDrawingViews}) {
            bool cancelled=false;cancel=false;
            try {method(scene,cancel,[&](int,const QString&){cancel=true;});}
            catch(const std::exception&){cancelled=true;}
            require(cancelled,"projection ignored cancellation");
        }
        std::cout<<"PASS: separated/overlapping parts, depth classification, mesh silhouette, wire and cancellation\n";
        return 0;
    } catch(const Standard_Failure& e) {std::cerr<<e.GetMessageString()<<'\n';}
      catch(const std::exception& e) {std::cerr<<e.what()<<'\n';}
    return 1;
}
