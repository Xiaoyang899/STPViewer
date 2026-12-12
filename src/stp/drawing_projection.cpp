#include "drawing.h"
#include "drawing_geometry.h"
#include "drawing_projection_common.h"
#include <numeric>
#include <limits>
#include <map>
#include <unordered_map>
#include <TopoDS_Iterator.hxx>
#include <TopTools_MapOfShape.hxx>
#include <BRepAdaptor_Curve.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <HLRBRep_Data.hxx>
#include <BRepLib.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <BndLib_Add3dCurve.hxx>
#include <GCPnts_QuasiUniformDeflection.hxx>
#include <HLRAlgo_Projector.hxx>
#include <HLRBRep_Algo.hxx>
#include <HLRBRep_HLRToShape.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_IndexedMapOfShape.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <gp_Ax2.hxx>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace Stp {
namespace {
void appendCurves(const TopoDS_Shape& edges, const gp_Ax2& frame, double tolerance, const std::atomic_bool& cancel,
                  QVector<QPolygonF>& output)
{
    if (edges.IsNull()) return;
    BRepLib::BuildCurves3d(edges);
    for (TopExp_Explorer it(edges, TopAbs_EDGE); it.More(); it.Next()) {
        Projection::checkCancel(cancel);
        const auto& edge = TopoDS::Edge(it.Current());
        if (BRep_Tool::Degenerated(edge)) continue;
        BRepAdaptor_Curve curve(edge);
        const double first = curve.FirstParameter(), last = curve.LastParameter();
        if (last <= first) continue;
        QPolygonF line;
        const auto append = [&](const gp_Pnt& p) {
            const auto local=p.XYZ()-frame.Location().XYZ();
            const QPointF point(local.Dot(frame.XDirection().XYZ()),-local.Dot(frame.YDirection().XYZ()));
            if (line.isEmpty() || line.back() != point) line.append(point);
        };
        if (curve.GetType() == GeomAbs_Line) {
            append(curve.Value(first));
            append(curve.Value(last));
        } else {
            GCPnts_QuasiUniformDeflection samples(curve, tolerance, first, last, GeomAbs_C0);
            if (!samples.IsDone()) throw std::runtime_error("无法生成投影曲线。");
            for (int i = 1; i <= samples.NbPoints(); ++i) append(samples.Value(i));
        }
        if (line.size() >= 2) output.append(std::move(line));
    }
}
struct Piece {
    TopoDS_Shape shape;
    Bnd_Box localBounds;
    gp_Trsf placement;
    int geometryId;
};

Bnd_Box physicalPieceBounds(const TopoDS_Shape& shape,const std::atomic_bool& cancel)
{
    Bnd_Box bounds;
    BRepBndLib::Add(shape,bounds,false);
    // Face bounds use the supporting surfaces. STEP can also carry a distinct
    // trimmed 3D edge within its sewing tolerance. HLR draws that actual edge.
    // Include its extrema for both overlap grouping and output validation.
    if (bounds.IsVoid() || bounds.IsOpen() || shape.ShapeType()>TopAbs_FACE) return bounds;
    TopTools_IndexedMapOfShape edges;
    TopExp::MapShapes(shape,TopAbs_EDGE,edges);
    for (int i=1;i<=edges.Extent();++i) {
        Projection::checkCancel(cancel);
        const auto& edge=TopoDS::Edge(edges(i));
        TopLoc_Location location;
        double first,last;
        if (BRep_Tool::Degenerated(edge) || BRep_Tool::Curve(edge,location,first,last).IsNull() ||
            !(first<last) || Precision::IsInfinite(first) || Precision::IsInfinite(last)) continue;
        BRepAdaptor_Curve curve(edge);
        Bnd_Box coarse;
        BndLib_Add3dCurve::Add(curve,first,last,0.,coarse);
        if (coarse.IsVoid() || (!bounds.IsOut(coarse.CornerMin()) && !bounds.IsOut(coarse.CornerMax()))) continue;
        // A spline control hull can be loose. Only extend the piece with the
        // tight bounds of this source curve on its actual trimming interval.
        Bnd_Box tight;
        BndLib_Add3dCurve::AddOptimal(curve,first,last,0.,tight);
        bounds.Add(tight);
    }
    return bounds;
}

std::vector<Piece> projectionPieces(const ExportScene& scene,const std::atomic_bool& cancel,Bnd_Box& bounds)
{
    struct DefinitionPiece {TopoDS_Shape shape;Bnd_Box box;int id;};
    std::map<int,std::vector<DefinitionPiece>> definitions;
    int nextGeometryId=0;
    std::vector<Piece> pieces;
    TopTools_MapOfShape visited;
    for (int id : scene.leaves) {
        Projection::checkCancel(cancel);
        const auto part = scene.document->occurrences.at(id).partIndex;
        const auto& trsf = scene.world.at(id);
        auto [it,inserted] = definitions.try_emplace(part);
        if (inserted) {
            const auto& definition = drawingShape(scene,part);
            if (definition.IsNull()) continue;
            // Independent solids/wires inside a compound can also have disjoint
            // projections. Keep each shell/solid intact for its own exact HLR.
            std::vector<TopoDS_Shape> todo{definition};
            while (!todo.empty()) {
                const auto shape = todo.back(); todo.pop_back();
                if (shape.ShapeType()==TopAbs_COMPOUND || shape.ShapeType()==TopAbs_COMPSOLID) {
                    for (TopoDS_Iterator child(shape); child.More(); child.Next()) todo.push_back(child.Value());
                } else {
                    const auto box=physicalPieceBounds(shape,cancel);
                    if (!box.IsVoid() && !box.IsOpen()) it->second.push_back({shape,box,nextGeometryId++});
                }
            }
        }
        for (const auto& [local,box,geometryId] : it->second) {
            auto placed = local.Moved(TopLoc_Location(trsf));
            if (visited.Add(placed)) {
                pieces.push_back({placed,box,trsf,geometryId});
                bounds.Add(box.Transformed(trsf));
            }
        }
    }
    if (pieces.empty()) throw std::runtime_error("范围内没有可投影的几何。");
    return pieces;
}

struct ProjectedBox { double x0,y0,z0,x1,y1,z1; };

ProjectedBox projectBox(const Piece& piece, const gp_Ax2& frame)
{
    double x0,y0,z0,x1,y1,z1;
    piece.localBounds.Get(x0,y0,z0,x1,y1,z1);
    ProjectedBox box{INFINITY,INFINITY,INFINITY,-INFINITY,-INFINITY,-INFINITY};
    for (double x : {x0,x1}) for (double y : {y0,y1}) for (double z : {z0,z1}) {
        auto p=gp_Pnt(x,y,z).Transformed(piece.placement).XYZ();
        const double u=p.Dot(frame.XDirection().XYZ()),v=p.Dot(frame.YDirection().XYZ()),d=p.Dot(frame.Direction().XYZ());
        box.x0=std::min(box.x0,u);box.x1=std::max(box.x1,u);
        box.y0=std::min(box.y0,v);box.y1=std::max(box.y1,v);
        box.z0=std::min(box.z0,d);box.z1=std::max(box.z1,d);
    }
    return box;
}

bool overlaps(const ProjectedBox& a,const ProjectedBox& b,double tol)
{
    return a.x1+tol>=b.x0 && b.x1+tol>=a.x0 && a.y1+tol>=b.y0 && b.y1+tol>=a.y0;
}

bool insideBounds(const DrawingView& view,const ProjectedBox& bounds,double allowance)
{
    for(const auto* paths : {&view.visible,&view.hidden}) {
        for(const auto& path:*paths)for(const auto& p:path) {
            // ProjectedBox uses CAD Y-up, DrawingView uses page Y-down.
            if(!std::isfinite(p.x()) || !std::isfinite(p.y()) ||
               p.x()<bounds.x0-allowance || p.x()>bounds.x1+allowance ||
               p.y()<-bounds.y1-allowance || p.y()>-bounds.y0+allowance)return false;
        }
    }
    return true;
}

using ProjectionKey = std::array<double,12>;
ProjectionKey projectionKey(const Piece& piece,const gp_Ax2& frame)
{
    ProjectionKey key{};
    key[0]=piece.geometryId;
    for(int r=1;r<=3;++r)for(int c=1;c<=3;++c)key[(r-1)*3+c]=piece.placement.Value(r,c);
    const auto t=piece.placement.TranslationPart();
    key[10]=t.Dot(frame.XDirection().XYZ());
    key[11]=t.Dot(frame.YDirection().XYZ());
    return key;
}

std::vector<std::vector<int>> groups(const std::vector<Piece>& pieces,const gp_Ax2& frame,
                                     const std::vector<ProjectedBox>& boxes,double tol,const std::atomic_bool& cancel)
{
    std::vector<int> order, parents(boxes.size());
    std::iota(parents.begin(),parents.end(),0);
    // A strictly rear copy of the very same solid (identical rotation and
    // exactly identical screen translation) adds no projected ink or new
    // occlusion. Every ray hitting it already hits its front copy. Its hidden
    // outline also coincides with ink of that copy. Overlapping depths, wire
    // models and even slightly shifted projected positions are retained.
    std::map<ProjectionKey,double> frontDepth;
    for(size_t i=0;i<pieces.size();++i) {
        if(pieces[i].shape.ShapeType()!=TopAbs_SOLID)continue;
        const auto key=projectionKey(pieces[i],frame);
        const auto [it,added]=frontDepth.emplace(key,boxes[i].z0);
        if(!added)it->second=std::max(it->second,boxes[i].z0);
    }
    for(size_t i=0;i<pieces.size();++i)
        if(pieces[i].shape.ShapeType()!=TopAbs_SOLID ||
           boxes[i].z1+tol>=frontDepth.at(projectionKey(pieces[i],frame)))order.push_back(int(i));
    auto root=[&](int a) {
        while (a!=parents[a]) {parents[a]=parents[parents[a]];a=parents[a];}
        return a;
    };
    std::sort(order.begin(),order.end(),[&](int a,int b){return boxes[a].x0<boxes[b].x0;});
    for (size_t i=0;i<order.size();++i) {
        Projection::checkCancel(cancel);
        const auto a=order[i];
        for(size_t j=i+1;j<order.size() && boxes[order[j]].x0<=boxes[a].x1+tol;++j) {
            const auto b=order[j];
            if (overlaps(boxes[a],boxes[b],tol)) parents[root(b)]=root(a);
        }
    }
    std::map<int,int> groupNumber;
    std::vector<std::vector<int>> result;
    for(int a : order) {
        const auto [it,added]=groupNumber.emplace(root(a),int(result.size()));
        if (added) result.emplace_back();
        result[it->second].push_back(a);
    }
    return result;
}
}

namespace {
struct Interval {double first,last;};
struct StraightLine {
    QPointF anchor, direction;
    std::array<std::vector<Interval>,2> intervals;
};

void mergeIntervals(std::vector<Interval>& spans,double epsilon)
{
    std::sort(spans.begin(),spans.end(),[](const Interval& a,const Interval& b){return a.first<b.first;});
    size_t count=0;
    for(const auto span:spans) {
        if(count && span.first<=spans[count-1].last+epsilon)
            spans[count-1].last=std::max(spans[count-1].last,span.last);
        else spans[count++]=span;
    }
    spans.resize(count);
}

void normalizeStraightLines(DrawingView& view,double epsilon,const std::atomic_bool& cancel)
{
    // A rear edge partly coincident with a visible edge, or a contour meeting
    // a split CAD edge, is the same printed ink even if the end vertices differ.
    std::map<std::array<double,3>,StraightLine> lines;
    const std::array<QVector<QPolygonF>*,2> layers{&view.visible,&view.hidden};
    for(size_t layer=0;layer<layers.size();++layer) {
        QVector<QPolygonF> curves;
        for(const auto& path:std::as_const(*layers[layer])) {
            Projection::checkCancel(cancel);
            if(path.size()!=2) {curves.append(path);continue;}
            auto direction=path.back()-path.front();
            const double length=std::hypot(direction.x(),direction.y());
            if(length<=epsilon)continue;
            direction/=length;
            const double dominant=std::abs(direction.x())>=std::abs(direction.y()) ? direction.x() : direction.y();
            if(dominant<0)direction=-direction;
            const auto& start=path.front();
            const double offset=direction.x()*start.y()-direction.y()*start.x();
            const std::array<double,3> key{std::nearbyint(direction.x()*1.e12),
                std::nearbyint(direction.y()*1.e12),std::nearbyint(offset/epsilon)};
            auto [it,inserted]=lines.try_emplace(key);
            auto& line=it->second;
            if(inserted) {line.anchor=start;line.direction=direction;}
            double t0=QPointF::dotProduct(path.front()-line.anchor,line.direction);
            double t1=QPointF::dotProduct(path.back()-line.anchor,line.direction);
            if(t0>t1)std::swap(t0,t1);
            line.intervals[layer].push_back({t0,t1});
        }
        layers[layer]->swap(curves);
    }
    for(auto& entry:lines) {
        auto& line=entry.second;
        auto& solid=line.intervals[0];
        auto& hidden=line.intervals[1];
        mergeIntervals(solid,epsilon);
        mergeIntervals(hidden,epsilon);
        const auto append=[&](QVector<QPolygonF>& output,double a,double b){
            if(b-a>epsilon)output.append(QPolygonF{line.anchor+line.direction*a,line.anchor+line.direction*b});
        };
        for(const auto span:solid)append(view.visible,span.first,span.last);
        size_t firstVisible=0;
        for(const auto span:hidden) {
            double start=span.first;
            while(firstVisible<solid.size() && solid[firstVisible].last<=start)++firstVisible;
            for(size_t i=firstVisible;i<solid.size() && solid[i].first<span.last;++i) {
                append(view.hidden,start,solid[i].first);
                start=std::max(start,solid[i].last);
                if(start>=span.last)break;
            }
            append(view.hidden,start,span.last);
        }
    }
}
}

void Projection::normalize(DrawingView& view,double extent,const std::atomic_bool& cancel)
{
    // Keep real small features. Quantize only at a numerical-noise scale,
    // verify full paths (both directions) after the hash, and prefer visible ink.
    const double epsilon=std::max(1.e-9,extent*1.e-11);
    std::unordered_multimap<size_t,const QPolygonF*> seen;
    const auto clean=[&](QVector<QPolygonF>& lines) {
        QVector<QPolygonF> unique;
        unique.reserve(lines.size());
        for (const auto& source : std::as_const(lines)) {
            checkCancel(cancel);
            QPolygonF path;
            for (const auto& p : source) {
                if (!std::isfinite(p.x()) || !std::isfinite(p.y())) continue;
                if (path.isEmpty() || (p-path.back()).manhattanLength()>epsilon) path.append(p);
            }
            if (path.size()<2) continue;
            const auto key=[&](const QPointF& a) {
                return std::pair<double,double>(std::nearbyint(a.x()/epsilon),std::nearbyint(a.y()/epsilon));
            };
            // Canonicalize both closed and open paths even when their two ends coincide.
            const bool reverse=std::lexicographical_compare(path.crbegin(),path.crend(),path.cbegin(),path.cend(),
                [&](const QPointF& a,const QPointF& b){return key(a)<key(b);});
            if (reverse) std::reverse(path.begin(),path.end());
            size_t hash=path.size();
            for (const auto& p : std::as_const(path)) {
                const auto xy=key(p);
                hash=(hash*1000003)^std::hash<double>{}(xy.first);
                hash=(hash*1000003)^std::hash<double>{}(xy.second);
            }
            const auto [begin,end]=seen.equal_range(hash);
            const bool duplicate=std::any_of(begin,end,[&](const auto& entry) {
                const auto& other=*entry.second;
                return other.size()==path.size() && std::equal(other.cbegin(),other.cend(),path.cbegin(),
                    [&](const QPointF& a,const QPointF& b){return key(a)==key(b);});
            });
            if (!duplicate) {unique.append(std::move(path));seen.emplace(hash,&unique.back());}
        }
        lines.swap(unique);
    };
    clean(view.visible);clean(view.hidden);
    normalizeStraightLines(view,epsilon,cancel);
}

DrawingViews makeDrawingViewSubset(const ExportScene& scene, std::atomic_bool& cancel,
                                  const ProgressCallback& progress,unsigned mask)
{
    if (!scene.document || scene.leaves.empty()) throw std::runtime_error("出图范围内没有零件。");
    Bnd_Box bounds;
    const auto pieces=projectionPieces(scene,cancel,bounds);
    const double extent=std::sqrt(bounds.SquareExtent());
    const double overlapTolerance=std::max(1.e-7,extent*1.e-10);
    const double curveTolerance=std::max(1.e-7,extent*1.e-5);
    DrawingViews result;
    int count=0,done=0;
    for(int v=0;v<4;++v) if(mask&(1u<<v)) ++count;
    for (int v=0;v<4;++v) {
        if(!(mask&(1u<<v))) continue;
        const auto& frame=Projection::frames()[v];
        std::vector<ProjectedBox> boxes;
        for(const auto& piece:pieces) boxes.push_back(projectBox(piece,frame));
        const auto batches=groups(pieces,frame,boxes,overlapTolerance,cancel);
        // Exact results of disjoint copies with the same geometry and linear
        // placement differ only by translation, including all obscured lines.
        std::map<ProjectionKey,int> frequencies;
        std::map<ProjectionKey,std::pair<QPointF,DrawingView>> translatedCopies;
        const auto translationKey=[&](int id) {
            auto key=projectionKey(pieces[id],frame);key[10]=key[11]=0.;return key;
        };
        for(const auto& group:batches)if(group.size()==1)++frequencies[translationKey(group.front())];
        for (size_t n=0;n<batches.size();++n) {
            Projection::checkCancel(cancel);
            const auto& group=batches[n];
            if (progress) progress(int(100*(done+double(n)/batches.size())/count),QStringLiteral("精确视图 %1/4 · 分组 %2/%3").arg(v+1).arg(n+1).arg(batches.size()));
            const auto key=translationKey(group.front());
            const bool reusable=group.size()==1 && frequencies.at(key)>1;
            const auto translation=pieces[group.front()].placement.TranslationPart();
            const QPointF offset(translation.Dot(frame.XDirection().XYZ()),-translation.Dot(frame.YDirection().XYZ()));
            const auto cached=translatedCopies.find(key);
            if(reusable && cached!=translatedCopies.end()) {
                const auto delta=offset-cached->second.first;
                for(const auto& path:cached->second.second.visible)result[v].visible.append(path.translated(delta));
                for(const auto& path:cached->second.second.hidden)result[v].hidden.append(path.translated(delta));
                continue;
            }
            DrawingView collected;

            // Within a connected overlap group one compound lets OCCT share
            // its sorted face/edge data for all attempts at mutual occlusion.
            // Hide(I,J) for every pair redundantly sorts/scans the whole group.
            BRep_Builder builder;
            TopoDS_Compound compound;builder.MakeCompound(compound);
            for(int id:group)builder.Add(compound,pieces[id].shape);
            const bool needsEdges=TopExp_Explorer(compound,TopAbs_EDGE).More();
            const bool hasSolids=TopExp_Explorer(compound,TopAbs_SOLID).More();
            auto envelope=boxes[group.front()];
            for(int id:group) {
                envelope.x0=std::min(envelope.x0,boxes[id].x0);
                envelope.x1=std::max(envelope.x1,boxes[id].x1);
                envelope.y0=std::min(envelope.y0,boxes[id].y0);
                envelope.y1=std::max(envelope.y1,boxes[id].y1);
            }
            // BRep bounds already include source topology tolerances. Allow
            // another sampling tolerance and roundoff at large global origins.
            const double magnitude=std::max({std::abs(envelope.x0),std::abs(envelope.y0),
                std::abs(envelope.x1),std::abs(envelope.y1),1.});
            const double allowance=std::max(curveTolerance*2,64*std::numeric_limits<double>::epsilon()*magnitude);
            for(int attempt=0;attempt<3;++attempt) {
                Projection::checkCancel(cancel);
                collected=DrawingView{};
                Handle(HLRBRep_Algo) algorithm=new HLRBRep_Algo;
                TopoDS_Shape geometry=compound;
                gp_Ax2 projector=frame;
                if(attempt) {
                    // OCCT can swallow a degenerate trimmed contour and replace
                    // the entire Add() operand with zero edges. Rotate the exact
                    // BRep geometry AND the camera together. X/Y/depth of every
                    // point in the original camera remain identical. A location-
                    // only transform leaves the problematic surface representation.
                    const gp_Dir axis=attempt==1?gp_Dir(.31,.65,.69):gp_Dir(.53,-.64,.49);
                    gp_Trsf rotation;
                    rotation.SetRotation(gp_Ax1(gp::Origin(),axis),attempt==1?.713:1.193);
                    geometry=BRepBuilderAPI_Transform(compound,rotation,true).Shape();
                    projector.Transform(rotation);
                    if(progress)progress(int(100*(done+double(n)/batches.size())/count),
                        QStringLiteral("精确视图 %1/4 · 重新计算退化轮廓").arg(v+1));
                }
                algorithm->Add(geometry);
                algorithm->Projector(HLRAlgo_Projector(projector));
                algorithm->Update();
                Projection::checkCancel(cancel);
                const auto& data=algorithm->DataStructure();
                if(needsEdges && (data.IsNull() || !data->NbEdges())) {
                    if(attempt==2)throw std::runtime_error("几何内核未能恢复完整精确投影。");
                    continue;
                }
                if(progress)progress(int(100*(done+(n+.25)/batches.size())/count),
                    QStringLiteral("精确视图 %1/4 · 遮挡计算 %2/%3").arg(v+1).arg(n+1).arg(batches.size()));
                algorithm->Hide();
                Projection::checkCancel(cancel);
                HLRBRep_HLRToShape edges(algorithm);
                // Extract the trimmed source 3D curves. Reconstructing a separate 2D
                // spline from those ranges can place its sampled points far
                // outside the physical bounds of the original CAD curve.
                for(const auto type:{HLRBRep_Sharp,HLRBRep_OutLine}) {
                    appendCurves(edges.CompoundOfEdges(type,true,true),projector,curveTolerance,cancel,collected.visible);
                    if(v!=1)appendCurves(edges.CompoundOfEdges(type,false,true),projector,curveTolerance,cancel,collected.hidden);
                }
                // An orthographic projection cannot leave the projected bounds
                // of its source geometry. Keep all members (including wires)
                // together through retries instead of deleting suspicious edges.
                if(!insideBounds(collected,envelope,allowance) || (hasSolids && collected.visible.isEmpty())) {
                    if(attempt==2)throw std::runtime_error("几何内核精确投影为空或超出模型几何范围。");
                    continue;
                }
                break;
            }
            if(reusable)translatedCopies.emplace(key,std::make_pair(offset,collected));
            result[v].visible+=collected.visible;
            result[v].hidden+=collected.hidden;
        }
        Projection::normalize(result[v],extent,cancel);
        ++done;
    }
    if(progress) progress(100,QStringLiteral("精确四视图已生成"));
    return result;
}
DrawingViews makeDrawingViews(const ExportScene& scene,std::atomic_bool& cancel,const ProgressCallback& progress)
{
    return makeDrawingViewSubset(scene,cancel,progress,0x0fu);
}
} // namespace Stp
