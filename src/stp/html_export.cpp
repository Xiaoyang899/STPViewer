#include "html_export.h"
#include "export_scene.h"
#include "pmi.h"
#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_Copy.hxx>
#include <BRepGProp.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <BRepTopAdaptor_FClass2d.hxx>
#include <BRep_Tool.hxx>
#include <BndLib_Add3dCurve.hxx>
#include <GCPnts_QuasiUniformDeflection.hxx>
#include <GProp_GProps.hxx>
#include <Poly_Polygon3D.hxx>
#include <Precision.hxx>
#include <Prs3d.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Iterator.hxx>
#include <TopoDS_Vertex.hxx>
#include <XCAFPrs.hxx>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QtEndian>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <set>
#include <stdexcept>

static void initializeHtmlResources() { Q_INIT_RESOURCE(html_viewer); }

namespace Stp {
namespace {
void checkCancel(const std::atomic_bool& cancel)
{
    if (cancel.load()) throw std::runtime_error("HTML 导出已取消");
}

QByteArray resource(const QString& name)
{
    QFile file(":/html-viewer/" + name);
    if (!file.open(QIODevice::ReadOnly)) throw std::runtime_error("缺少 HTML 查看器资源");
    return file.readAll();
}

QByteArray jsonText(const QJsonObject& object)
{
    auto bytes = QJsonDocument(object).toJson(QJsonDocument::Compact);
    // User-controlled STEP names may contain a literal closing script tag.
    return bytes.replace("<", "\\u003c");
}

// Treat both Float32 coordinates and Uint32 indices as little-endian words.
// Modulo differences and ZigZag are exactly reversible, including signed zero.
// Group byte lanes so that DEFLATE sees runs of similar high bytes.
QByteArray packWords(const QByteArray& source, int stride, const std::atomic_bool& cancel)
{
    const auto count=source.size()/(4*stride);
    QByteArray result(source.size(),Qt::Uninitialized);
    std::array<quint32,3> previous{};
    auto* output=result.data();
    const auto* input=source.constData();
    for (qsizetype row=0;row<count;++row) {
        if ((row&16383)==0) checkCancel(cancel);
        for (int axis=0;axis<stride;++axis) {
            const auto word=qFromLittleEndian<quint32>(input);
            input+=4;
            const quint32 delta=word-previous[axis];
            previous[axis]=word;
            const quint32 folded=(delta<<1)^(0u-(delta>>31));
            for (int byte=0;byte<4;++byte)
                output[(4*axis+byte)*count+row]=char(folded>>(8*byte));
        }
    }
    return result;
}

QJsonObject encodedBlock(const QByteArray& raw, const std::atomic_bool& cancel, int stride=0)
{
    checkCancel(cancel);
    if (quint64(raw.size())>std::numeric_limits<quint32>::max())
        throw std::runtime_error("HTML 单个数据块过大。");
    QByteArray data=raw;
    QString codec=QStringLiteral("raw");
    if (!raw.isEmpty()) {
        const auto compressed=qCompress(stride ? packWords(raw,stride,cancel) : raw,6);
        // Qt prefixes a big-endian size. The browser consumes the standard
        // zlib stream and bounds its output using the explicit size field.
        if (compressed.size()>4 && compressed.size()-4<raw.size()) {
            data=compressed.sliced(4);
            codec=stride ? QStringLiteral("delta%1").arg(stride) : QStringLiteral("deflate");
        }
    }
    checkCancel(cancel);
    return {{"codec",codec},{"size",qint64(raw.size())},{"data",QString::fromLatin1(data.toBase64())}};
}

QString colorCode(const Quantity_ColorRGBA& value)
{
    double r, g, b;
    value.GetRGB().Values(r, g, b, Quantity_TOC_sRGB);
    return QColor::fromRgbF(r, g, b, value.Alpha()).name(QColor::HexArgb);
}

void collectFaceColors(const TopoDS_Shape& shape, const QString& inherited,
                       const XCAFPrs_IndexedDataMapOfShapeStyle& styles,
                       const TopTools_IndexedMapOfShape& faces, std::map<int,QString>& colors)
{
    QString color = inherited;
    if (const auto* style = styles.Seek(shape)) {
        if (style->IsSetColorSurf()) color = colorCode(style->GetColorSurfRGBA());
        else if (!style->Material().IsNull()) color = colorCode(style->Material()->BaseColor());
    }
    if (shape.ShapeType() == TopAbs_FACE) {
        if (!color.isEmpty()) colors[faces.FindIndex(shape)] = color;
        return;
    }
    // The occurrence supplies the definition's own style. Only propagate
    // styles of subshapes here so a component label can override its base.
    for (TopoDS_Iterator child(shape); child.More(); child.Next())
        collectFaceColors(child.Value(), color, styles, faces, colors);
}

void addWord(QByteArray& buffer, quint32 word)
{
    word = qToLittleEndian(word);
    buffer.append(reinterpret_cast<const char*>(&word), sizeof(word));
}
void addFloat(QByteArray& buffer, double number)
{
    const float value = float(number);
    if (!std::isfinite(value)) throw std::runtime_error("网格包含无效坐标");
    quint32 bits;
    static_assert(sizeof(value) == sizeof(bits));
    std::memcpy(&bits, &value, sizeof(bits));
    addWord(buffer, bits);
}

QJsonArray xyz(const gp_Pnt& point)
{
    return {point.X(), point.Y(), point.Z()};
}

QJsonArray xyz(const gp_Dir& direction)
{
    return {direction.X(), direction.Y(), direction.Z()};
}

QJsonValue quantity(std::optional<double> value)
{
    return value && std::isfinite(*value) && *value>0. ? QJsonValue(*value) : QJsonValue::Null;
}

QJsonObject properties(const PartDefinition& part)
{
    const auto density = effectiveDensity(part);
    const auto material = effectiveMaterial(part);
    QJsonObject result{
        {"name",part.name}, {"number",part.number}, {"material",material},
        {"materialSource",material.isEmpty() ? "missing" : materialEditable(part) ? "manual" : "step"},
        {"density",quantity(density)}, {"densitySource",!density ? "missing" : densityEditable(part) ? "manual" : "step"},
        {"area",quantity(part.areaMm2)}, {"volume",quantity(part.volumeMm3)}, {"mass",quantity(effectiveMass(part))},
        {"validSolid",part.validSolid}, {"centroid",QJsonValue::Null}, {"bbox",QJsonValue::Null}
    };
    if (part.bboxValid) result["bbox"] = QJsonArray{part.bboxMm[0],part.bboxMm[1],part.bboxMm[2]};
    if (part.validSolid && part.volumeMm3) {
        GProp_GProps volume;
        BRepGProp::VolumeProperties(part.shape,volume,true);
        if (volume.Mass()>0.) result["centroid"] = xyz(volume.CentreOfMass());
    }
    return result;
}

void setAxis(QJsonObject& feature, const gp_Ax1& axis)
{
    feature["point"] = xyz(axis.Location());
    feature["axis"] = xyz(axis.Direction());
}

QJsonObject surfaceData(const TopoDS_Face& face, int id)
{
    QJsonObject result{{"id",id},{"kind","other"},{"area",QJsonValue::Null}};
    if (!BRep_Tool::IsGeometric(face)) return result;
    BRepAdaptor_Surface surface(face);
    switch (surface.GetType()) {
    case GeomAbs_Plane: {
        result["kind"] = "plane";
        auto normal = surface.Plane().Axis();
        if (face.Orientation()==TopAbs_REVERSED) normal.Reverse();
        setAxis(result,normal);
        break;
    }
    case GeomAbs_Cylinder:
        result["kind"] = "cylinder";
        setAxis(result,surface.Cylinder().Axis());
        result["radius"] = surface.Cylinder().Radius();
        break;
    case GeomAbs_Cone:
        result["kind"] = "cone";
        setAxis(result,surface.Cone().Axis());
        break;
    case GeomAbs_Sphere:
        result["kind"] = "sphere";
        result["center"] = xyz(surface.Sphere().Location());
        result["radius"] = surface.Sphere().Radius();
        break;
    case GeomAbs_Torus:
        result["kind"] = "torus";
        setAxis(result,surface.Torus().Axis());
        result["majorRadius"] = surface.Torus().MajorRadius();
        result["minorRadius"] = surface.Torus().MinorRadius();
        break;
    default: break;
    }
    GProp_GProps area;
    const auto error = BRepGProp::SurfaceProperties(face,area,1.e-8,true);
    if (std::isfinite(error) && error>=0.) result["area"] = quantity(area.Mass());
    return result;
}

// Keep CAD topology and quantities independent of the display polyline.
// Polygon-only STEP presentations have no analytic geometry to measure.
std::vector<gp_Pnt> edgePolyline(const TopoDS_Edge& edge, double deflection, QJsonObject* feature = nullptr)
{
    std::vector<gp_Pnt> points;
    if (!BRep_Tool::IsGeometric(edge)) {
        TopLoc_Location location;
        const auto& polygon = BRep_Tool::Polygon3D(edge,location);
        if (!polygon.IsNull())
            for (const auto& p : polygon->Nodes()) points.push_back(p.Transformed(location.Transformation()));
        return points;
    }
    BRepAdaptor_Curve curve(edge);
    const double first=curve.FirstParameter(), last=curve.LastParameter();
    if (!(first<last) || Precision::IsInfinite(first) || Precision::IsInfinite(last)) return points;
    if (feature) {
        GProp_GProps length;
        BRepGProp::LinearProperties(edge,length,true,false);
        (*feature)["length"] = quantity(length.Mass());
    }
    if (curve.GetType()==GeomAbs_Line) {
        if (feature) {
            (*feature)["kind"]="line";
            setAxis(*feature,gp_Ax1(curve.Value(first),curve.Line().Direction()));
        }
        return {curve.Value(first),curve.Value(last)};
    }
    if (curve.GetType()==GeomAbs_Circle) {
        const auto circle=curve.Circle();
        deflection = std::min(deflection,std::max(Precision::Confusion(),circle.Radius()*.001));
        if (feature) {
            (*feature)["kind"]="circle";
            setAxis(*feature,circle.Axis());
            (*feature)["center"]=xyz(circle.Location());
            (*feature)["radius"]=circle.Radius();
        }
    }
    GCPnts_QuasiUniformDeflection samples(curve,deflection,first,last,GeomAbs_C0);
    if (samples.IsDone()) {
        points.reserve(samples.NbPoints());
        for (int i=1;i<=samples.NbPoints();++i) points.push_back(samples.Value(i));
    }
    return points;
}

QByteArray addTopology(QJsonObject& mesh, const PartDefinition& part, const TopTools_MapOfShape& boundaryOnly,
                       const std::atomic_bool& cancel, QStringList& diagnostics, const ProgressCallback& progress)
{
    TopTools_IndexedMapOfShape vertices, edges;
    TopExp::MapShapes(part.shape,TopAbs_VERTEX,vertices);
    TopExp::MapShapes(part.shape,TopAbs_EDGE,edges);
    TopTools_MapOfShape freeEdges;
    for (TopExp_Explorer it(part.shape,TopAbs_EDGE,TopAbs_FACE);it.More();it.Next()) freeEdges.Add(it.Current());
    QJsonArray coordinates, features;
    QByteArray positions;
    for (int i=1;i<=vertices.Extent();++i) {
        checkCancel(cancel);
        coordinates.append(xyz(BRep_Tool::Pnt(TopoDS::Vertex(vertices(i)))));
    }
    const double size=std::hypot(part.bboxMm[0],part.bboxMm[1],part.bboxMm[2]);
    const double deflection=part.bboxValid ? std::clamp(size*.00015,1.e-6,.05) : .01;
    int omitted=0;
    for (int i=1;i<=edges.Extent();++i) {
        checkCancel(cancel);
        if (progress && (i==1 || i%256==0))
            progress(55+30*i/edges.Extent(),QStringLiteral("读取 CAD 边 %1/%2").arg(i).arg(edges.Extent()));
        const auto& edge=TopoDS::Edge(edges(i));
        if (BRep_Tool::Degenerated(edge)) continue;
        QJsonObject feature{{"id",i},{"free",freeEdges.Contains(edge)},{"kind","other"},
                            {"length",QJsonValue::Null},{"start",qint64(positions.size()/12)}};
        if (boundaryOnly.Contains(edge)) feature["boundaryOnly"]=true;
        std::vector<gp_Pnt> points;
        try { points=edgePolyline(edge,deflection,&feature); }
        catch (const Standard_Failure&) { ++omitted; continue; }
        if (points.size()<2) { ++omitted; continue; }
        TopoDS_Vertex a,b;
        TopExp::Vertices(edge,a,b);
        if (!a.IsNull()) feature["a"]=vertices.FindIndex(a)-1;
        if (!b.IsNull()) feature["b"]=vertices.FindIndex(b)-1;
        feature["count"]=qint64(points.size());
        for (const auto& p:points) {
            addFloat(positions,p.X()); addFloat(positions,p.Y()); addFloat(positions,p.Z());
        }
        features.append(feature);
    }
    if (omitted)
        diagnostics << QStringLiteral("%1 有 %2 条边缺少可显示的有限曲线。").arg(part.name).arg(omitted);
    mesh["vertices"]=coordinates;
    mesh["edges"]=features;
    return positions;
}

// A mesher can return a successful status for a sliver or the complement of
// a trimmed face. Check the independent CAD geometry before using a retry.
bool checkRecoveredMesh(const TopoDS_Face& face, const Poly_Triangulation& mesh,
                        const TopLoc_Location& location, double chord, QJsonObject& data,
                        const std::atomic_bool& cancel)
{
    const double area=data.value("area").toDouble();
    if (!(area>0.) || !mesh.HasUVNodes()) return false;
    Bnd_Box bounds;
    BRepBndLib::AddOptimal(face,bounds,false,true);
    // An edge's 3D curve can extend beyond its supporting surface's UV box.
    for (TopExp_Explorer it(face,TopAbs_EDGE);it.More();it.Next()) {
        const auto& edge=TopoDS::Edge(it.Current());
        if (BRep_Tool::Degenerated(edge)) continue;
        BRepAdaptor_Curve curve(edge);
        Bnd_Box trim;
        BndLib_Add3dCurve::AddOptimal(curve,curve.FirstParameter(),curve.LastParameter(),
                                     BRep_Tool::Tolerance(edge),trim);
        bounds.Add(trim);
    }
    if (bounds.IsVoid() || bounds.IsOpen()) return false;
    const auto point=[&](int i) { return mesh.Node(i).Transformed(location.Transformation()); };
    for (int i=1;i<=mesh.NbNodes();++i)
        if (bounds.IsOut(point(i))) return false;

    BRepAdaptor_Surface surface(face);
    BRepTopAdaptor_FClass2d trim(face,Precision::Confusion());
    double triangleArea=0.;
    for (int i=1;i<=mesh.NbTriangles();++i) {
        if ((i&255)==0) checkCancel(cancel);
        int a,b,c;
        mesh.Triangle(i).Get(a,b,c);
        const auto p=point(a), q=point(b), r=point(c);
        const auto u=mesh.UVNode(a).XY(), v=mesh.UVNode(b).XY(), w=mesh.UVNode(c).XY();
        const auto uv=(u+v+w)/3.;
        const auto state=trim.Perform(gp_Pnt2d(uv));
        if (state!=TopAbs_IN && state!=TopAbs_ON) return false;
        const auto nearSurface=[&](const gp_XY& param, const gp_XYZ& xyz) {
            return surface.Value(param.X(),param.Y()).Distance(gp_Pnt(xyz))<=chord;
        };
        if (!nearSurface(uv,(p.XYZ()+q.XYZ()+r.XYZ())/3.) ||
            !nearSurface((u+v)*.5,(p.XYZ()+q.XYZ())*.5) ||
            !nearSurface((v+w)*.5,(q.XYZ()+r.XYZ())*.5) ||
            !nearSurface((w+u)*.5,(r.XYZ()+p.XYZ())*.5)) return false;
        triangleArea+=.5*gp_Vec(p,q).Crossed(gp_Vec(p,r)).Magnitude();
    }
    const double error=std::abs(triangleArea/area-1.);
    if (!(error<.005)) return false;
    data["meshFallback"]=true;
    data["meshDeflection"]=chord;
    data["meshRelativeAreaError"]=error;
    return true;
}

Handle(Poly_Triangulation) retryFaceMesh(const TopoDS_Face& original, TopLoc_Location& location,
                                        QJsonObject& data, const std::atomic_bool& cancel)
{
    // A thin trim can be lost at the deflection chosen for a whole assembly.
    // Retry in isolation at the face's own scale without modifying the document.
    if (!BRep_Tool::IsGeometric(original)) return {};
    Bnd_Box bounds;
    BRepBndLib::Add(original,bounds,false);
    if (bounds.IsVoid() || bounds.IsOpen()) return {};
    const auto deflection=std::clamp(std::sqrt(bounds.SquareExtent())*.0005,1.e-6,.01);
    // Over-refinement of near-coincident trims can itself cause wire
    // intersections. The last attempt relaxes chord but tightens angle.
    constexpr double relaxedChord=.05;
    for (const auto chord:{deflection,std::max(1.e-7,deflection*.1),relaxedChord}) {
        checkCancel(cancel);
        try {
            const auto face=TopoDS::Face(BRepBuilderAPI_Copy(original,false,false).Shape());
            const bool relaxed=chord==relaxedChord;
            BRepMesh_IncrementalMesh mesher(face,chord,false,relaxed ? .075 : .15);
            const auto mesh=BRep_Tool::Triangulation(face,location);
            if (mesh.IsNull() || !mesh->NbTriangles()) continue;
            if (!relaxed || checkRecoveredMesh(original,*mesh,location,chord,data,cancel)) return mesh;
        } catch (const Standard_Failure&) {
            // The original edge geometry is still usable if retries fail.
        }
    }
    return {};
}

QJsonObject partMesh(const PartDefinition& part, const std::atomic_bool& cancel, QStringList& diagnostics,
                     bool& hasGeometry, const ProgressCallback& progress)
{
    TopTools_IndexedMapOfShape faces;
    if (!part.shape.IsNull()) TopExp::MapShapes(part.shape, TopAbs_FACE, faces);
    // The normal UI already tessellates each definition. A caller may have a
    // freshly imported BRep without meshes. Tessellate a private topology copy.
    std::unique_ptr<BRepBuilderAPI_Copy> copy;
    for (int i = 1; i <= faces.Extent(); ++i) {
        TopLoc_Location location;
        if (BRep_Tool::Triangulation(TopoDS::Face(faces(i)), location).IsNull()) {
            checkCancel(cancel);
            if (progress) progress(-1,QStringLiteral("生成显示网格"));
            copy = std::make_unique<BRepBuilderAPI_Copy>(part.shape, false, false);
            Bnd_Box bounds;
            BRepBndLib::Add(copy->Shape(), bounds);
            BRepMesh_IncrementalMesh mesh(copy->Shape(), std::max(1.e-6, Prs3d::GetDeflection(bounds, 0.001, 0.1)), false, 0.35);
            break;
        }
    }
    std::map<int, QString> faceColors;
    if (!part.label.IsNull() && !faces.IsEmpty()) {
        XCAFPrs_IndexedDataMapOfShapeStyle styles;
        XCAFPrs::CollectStyleSettings(part.label, {}, styles);
        if (!styles.IsEmpty() && part.shape.ShapeType() != TopAbs_FACE)
            for (TopoDS_Iterator child(part.shape); child.More(); child.Next())
                collectFaceColors(child.Value(), {}, styles, faces, faceColors);
    }
    QByteArray positions, indices;
    QJsonArray ranges, surfaces;
    TopTools_MapOfShape boundaryOnly;
    for (int f = 1; f <= faces.Extent(); ++f) {
        checkCancel(cancel);
        if (progress && (f==1 || f%128==0))
            progress(55*f/faces.Extent(),QStringLiteral("读取曲面 %1/%2").arg(f).arg(faces.Extent()));
        const auto& original = TopoDS::Face(faces(f));
        try { surfaces.append(surfaceData(original,f)); }
        catch (const Standard_Failure&) {
            surfaces.append(QJsonObject{{"id",f},{"kind","other"},{"area",QJsonValue::Null}});
            diagnostics << QStringLiteral("%1 的面 %2 缺少可靠的曲面属性。").arg(part.name).arg(f);
        }
        const auto face = copy ? TopoDS::Face(copy->ModifiedShape(original)) : original;
        TopLoc_Location location;
        auto mesh = BRep_Tool::Triangulation(face, location);
        if (mesh.IsNull() || !mesh->NbTriangles()) {
            auto data=surfaces.last().toObject();
            mesh=retryFaceMesh(original,location,data,cancel);
            if (data.contains("meshFallback")) {
                surfaces.replace(f-1,data);
                diagnostics << QStringLiteral("零件 %1 的面 %2 采用降级显示网格，弦差设定 %3 mm，面积偏差 %4%，工程属性仍取原始 CAD 几何。")
                    .arg(part.name).arg(f).arg(data["meshDeflection"].toDouble())
                    .arg(data["meshRelativeAreaError"].toDouble()*100.,0,'g',4);
            }
        }
        if (mesh.IsNull()) {
            for (TopExp_Explorer edge(original,TopAbs_EDGE);edge.More();edge.Next()) boundaryOnly.Add(edge.Current());
            auto data=surfaces.last().toObject();
            data["boundaryOnly"]=true;
            surfaces.replace(f-1,data);
            // Preserve the empty index range so every following CAD face ID,
            // color and analytical property still refer to the same source face.
            ranges.append(QJsonArray{f,qint64(indices.size()/4)});
            diagnostics << QStringLiteral("零件 %1 的面 %2 在局部细分重试后仍缺少网格，仅显示其可用 CAD 边界。").arg(part.name).arg(f);
            continue;
        }
        const auto first = positions.size() / 12;
        if (quint64(first) + quint64(mesh->NbNodes()) > std::numeric_limits<quint32>::max())
            throw std::runtime_error("单个零件的网格超出浏览器索引范围");
        for (int i = 1; i <= mesh->NbNodes(); ++i) {
            if ((i & 8191) == 0) checkCancel(cancel);
            const auto p = mesh->Node(i).Transformed(location.Transformation());
            addFloat(positions, p.X()); addFloat(positions, p.Y()); addFloat(positions, p.Z());
        }
        for (int i = 1; i <= mesh->NbTriangles(); ++i) {
            if ((i & 8191) == 0) checkCancel(cancel);
            int a, b, c;
            mesh->Triangle(i).Get(a,b,c);
            if (face.Orientation() == TopAbs_REVERSED) std::swap(b,c);
            for (const int v : {a,b,c}) addWord(indices, quint32(first + v - 1));
        }
        QJsonArray range{f, qint64(indices.size() / 4)};
        const auto color = faceColors.find(f);
        if (color != faceColors.end()) range.append(color->second);
        ranges.append(range);
    }
    QJsonObject mesh{{"faces",ranges},{"surfaces",surfaces},{"props",properties(part)}};
    QByteArray lines;
    if (!part.shape.IsNull()) lines=addTopology(mesh,part,boundaryOnly,cancel,diagnostics,progress);
    if (indices.isEmpty() && mesh["edges"].toArray().isEmpty() && mesh["vertices"].toArray().isEmpty()) {
        // Empty product definitions belong in the tree and BOM but should
        // contribute neither invented points nor a bounding box at the origin.
        mesh["empty"]=true;
        mesh["edges"]=QJsonArray{};
        mesh["vertices"]=QJsonArray{};
        diagnostics << QStringLiteral("零件 %1 没有可显示的几何，保留其装配层级和工程属性。").arg(part.name);
    } else hasGeometry=true;
    if (progress) progress(85,QStringLiteral("压缩工程属性和拓扑"));
    QJsonObject result{{"attributes",encodedBlock(jsonText(mesh),cancel)}};
    if (progress) progress(90,QStringLiteral("压缩三角网格"));
    result["p"]=encodedBlock(positions,cancel,3);
    result["i"]=encodedBlock(indices,cancel,1);
    if (progress) progress(97,QStringLiteral("压缩 CAD 边线"));
    result["edgePoints"]=encodedBlock(lines,cancel,3);
    return result;
}

QJsonArray matrix(const gp_Trsf& transform)
{
    QJsonArray result;
    for (int col = 1; col <= 4; ++col) {
        for (int row = 1; row <= 3; ++row) result.append(transform.Value(row,col));
        result.append(col == 4 ? 1 : 0);
    }
    return result;
}

void presentationGeometry(const TopoDS_Shape& shape, QJsonArray& lines, QJsonArray& triangles,
                          const std::atomic_bool& cancel)
{
    TopTools_IndexedMapOfShape edges;
    TopExp::MapShapes(shape,TopAbs_EDGE,edges);
    for (int i=1;i<=edges.Extent();++i) {
        checkCancel(cancel);
        const auto& edge=TopoDS::Edge(edges(i));
        if (BRep_Tool::Degenerated(edge)) continue;
        QJsonArray line;
        for (const auto& p:edgePolyline(edge,.005)) line.append(xyz(p));
        if (line.size()>=2) lines.append(line);
    }
    for (TopExp_Explorer it(shape,TopAbs_FACE);it.More();it.Next()) {
        checkCancel(cancel);
        const auto& face=TopoDS::Face(it.Current());
        TopLoc_Location location;
        auto mesh=BRep_Tool::Triangulation(face,location);
        if (mesh.IsNull() && BRep_Tool::IsGeometric(face)) {
            auto copy=BRepBuilderAPI_Copy(face,false,false).Shape();
            BRepMesh_IncrementalMesh mesher(copy,.005,false,.35);
            mesh=BRep_Tool::Triangulation(TopoDS::Face(copy),location);
        }
        if (mesh.IsNull()) continue;
        for (int i=1;i<=mesh->NbTriangles();++i) {
            int a,b,c;
            mesh->Triangle(i).Get(a,b,c);
            if (face.Orientation()==TopAbs_REVERSED) std::swap(b,c);
            for (int v:{a,b,c}) triangles.append(xyz(mesh->Node(v).Transformed(location.Transformation())));
        }
    }
}

void semanticGeometry(const PmiRecord& record,QJsonObject& annotation,QJsonArray& lines)
{
    if (record.fallback==PmiFallback::None) return;
    QString label=record.valueText;
    const auto line=[&](const gp_Pnt& a,const gp_Pnt& b) {lines.append(QJsonArray{xyz(a),xyz(b)});};
    switch (record.fallback) {
    case PmiFallback::Linear: {
        const gp_Vec span(record.point1,record.point2);
        if (span.SquareMagnitude()<=Precision::SquareConfusion()) return;
        const gp_Vec delta(record.point1,record.textPosition);
        const auto offset=delta-span*(delta.Dot(span)/span.SquareMagnitude());
        const auto a=record.point1.Translated(offset), b=record.point2.Translated(offset);
        line(record.point1,a);
        line(a,b);
        line(b,record.point2);
        break;
    }
    case PmiFallback::Angular:
        line(record.point1,record.angleCenter);
        line(record.angleCenter,record.point2);
        break;
    case PmiFallback::Radius:
    case PmiFallback::Diameter: {
        const bool diameter=record.fallback==PmiFallback::Diameter;
        const auto& circle=record.circle;
        const gp_Vec axis(circle.Axis().Direction());
        auto radial=gp_Vec(circle.Location(),record.textPosition);
        radial-=axis*radial.Dot(axis);
        if (radial.SquareMagnitude()<=Precision::SquareConfusion()) radial=gp_Vec(circle.XAxis().Direction());
        radial.Normalize();
        radial*=circle.Radius();
        const auto rim=circle.Location().Translated(radial);
        line(diameter ? circle.Location().Translated(-radial) : circle.Location(),rim);
        line(rim,record.textPosition);
        label.prepend(diameter ? QStringLiteral("Ø") : QStringLiteral("R"));
        break;
    }
    case PmiFallback::DatumText:
        line(record.point1,record.textPosition);
        label=record.datumText;
        break;
    case PmiFallback::None: return;
    }
    annotation["position"]=xyz(record.textPosition);
    annotation["label"]=label;
}

QJsonArray annotations(const ExportScene& scene, QStringList& diagnostics, const std::atomic_bool& cancel)
{
    const auto& doc=*scene.document;
    const auto catalog=buildPmiCatalog(doc);
    std::map<QString,int> ids;
    for (int i:scene.leaves) ids.emplace(doc.occurrences.at(i).id,i);
    const auto total=std::count_if(doc.occurrences.begin(),doc.occurrences.end(),
                                   [](const Occurrence& o){return o.partIndex>=0;});
    const bool complete=!doc.occurrenceScopeApplied && size_t(total)==scene.leaves.size();
    // Free-form importer diagnostics can identify parts outside a shared subset.
    if (complete) diagnostics=doc.diagnostics;
    else diagnostics << QStringLiteral("仅包含导出范围内的 %1 个实例和关联完整的标注。").arg(scene.leaves.size());
    diagnostics.append(catalog.diagnostics);
    diagnostics.removeDuplicates();
    QJsonArray result;
    for (const auto& record:catalog.records) {
        checkCancel(cancel);
        QJsonArray owners;
        for (const auto& id:record.ownerOccurrenceIds) {
            const auto it=ids.find(id);
            if (it!=ids.end()) owners.append(it->second);
        }
        if (!complete && (!record.associationComplete || owners.isEmpty() ||
                          owners.size()!=record.ownerOccurrenceIds.size())) continue;
        QJsonObject annotation{{"id",record.id},{"name",record.name},{"kind",pmiKindText(record.kind)},
                               {"status",pmiStatusText(record.status)},{"text",record.semanticText},
                               {"reason",record.reason},{"owners",owners},
                               {"verified",record.occurrencePlacementVerified && owners.size()==1}};
        QJsonArray lines,triangles;
        try {
            if (!record.graphicalPresentation.IsNull())
                presentationGeometry(record.graphicalPresentation,lines,triangles,cancel);
            else semanticGeometry(record,annotation,lines);
        } catch (const Standard_Failure&) {
            lines={};
            triangles={};
        }
        if (lines.isEmpty() && triangles.isEmpty() && !annotation.contains("position") &&
            (record.status==PmiStatus::SourceGraphics || record.status==PmiStatus::SemanticFallback)) {
            annotation["status"]=pmiStatusText(PmiStatus::SemanticOnly);
            annotation["reason"]=QStringLiteral("未取得可在浏览器显示的标注图形。");
        }
        annotation["lines"]=lines;
        annotation["triangles"]=triangles;
        result.append(annotation);
    }
    return result;
}

void writeBytes(QIODevice& output,const QByteArray& bytes)
{
    if (output.write(bytes)!=bytes.size()) throw std::runtime_error(output.errorString().toStdString());
}

void writeAttachments(QIODevice& output,const HtmlAttachments& attachments,const std::atomic_bool& cancel,
                      const ProgressCallback& progress)
{
    writeBytes(output,",\"attachments\":{");
    bool first=true;
    const auto total=QFileInfo(attachments.pdfPath).size()+QFileInfo(attachments.dxfPath).size();
    qint64 written=0;
    const auto embed=[&](const char* kind,const QString& path) {
        if (path.isEmpty()) return;
        QFile source(path);
        if (!source.open(QIODevice::ReadOnly) || source.size()<=0)
            throw std::runtime_error(QStringLiteral("无法读取图纸附件 %1").arg(QFileInfo(path).fileName()).toStdString());
        if (!first) writeBytes(output,",");
        first=false;
        writeBytes(output,QByteArray("\"")+kind+"\":");
        auto entry=jsonText({{"name",QFileInfo(path).fileName()},{"size",source.size()}});
        entry.chop(1);
        writeBytes(output,entry+",\"blocks\":[");
        // Bound memory for large DXF drawings. PDF streams may already be
        // compressed, so each block independently falls back to raw bytes.
        qint64 left=source.size();
        while (left>0) {
            checkCancel(cancel);
            const auto count=std::min<qint64>(left,1024*1024);
            const auto bytes=source.read(count);
            if (bytes.size()!=count) throw std::runtime_error("图纸附件读取不完整");
            if (source.pos()>count) writeBytes(output,",");
            writeBytes(output,jsonText(encodedBlock(bytes,cancel)));
            left-=count;
            written+=count;
            if (progress && total>0) progress(90+std::min(8,int(8.*written/total)),
                QStringLiteral("嵌入图纸附件 %1 / %2 KiB").arg((written+1023)/1024).arg((total+1023)/1024));
        }
        writeBytes(output,"]}");
    };
    embed("pdf",attachments.pdfPath);
    embed("dxf",attachments.dxfPath);
    writeBytes(output,"}");
}
} // namespace

void writeInteractiveHtml(const QString& path, const ExportScene& scene, std::atomic_bool& cancel,
                          const ProgressCallback& progress, const HtmlAttachments& attachments)
{
    initializeHtmlResources();
    checkCancel(cancel);
    if (progress) progress(0,QStringLiteral("收集导出范围和装配实例…"));
    if (!scene.document || scene.leaves.empty()) throw std::runtime_error("请选择需要导出的零件");
    const auto& doc = *scene.document;
    const QFileInfo source(doc.sourcePath), dest(path);
    if (!doc.sourcePath.isEmpty() && (source.absoluteFilePath() == dest.absoluteFilePath()
        || (dest.exists() && dest.canonicalFilePath() == source.canonicalFilePath())))
        throw std::runtime_error("不能覆盖当前导入的 STEP");
    std::set<int> included, roots(scene.roots.begin(), scene.roots.end());
    std::map<int,int> meshIds;
    std::vector<int> definitions;
    for (int leaf : scene.leaves) {
        checkCancel(cancel);
        const int part = doc.occurrences.at(leaf).partIndex;
        if (part < 0) throw std::runtime_error("导出范围包含无效零件");
        if (meshIds.emplace(part, int(definitions.size())).second) definitions.push_back(part);
        for (int i = leaf; i >= 0 && included.insert(i).second; i = doc.occurrences.at(i).parent)
            if (roots.count(i)) break;
    }
    QJsonArray nodes;
    for (int i : included) {
        checkCancel(cancel);
        const auto& occurrence = doc.occurrences.at(i);
        QJsonObject node{{"id",i},{"name",occurrence.name},{"parent", included.count(occurrence.parent) ? occurrence.parent : -1}};
        if (occurrence.partIndex >= 0) {
            node["mesh"] = meshIds.at(occurrence.partIndex);
            node["matrix"] = matrix(scene.world.at(i));
            node["originalMatrix"] = matrix(occurrence.worldTransform);
            auto color = scene.colors.find(i);
            if (color != scene.colors.end()) node["paint"] = color->second.name(QColor::HexArgb);
            node["base"] = occurrenceBaseColor(doc,i).name(QColor::HexArgb);
            QJsonObject overrides;
            for (auto it = scene.colors.faces.lower_bound({i,0}); it != scene.colors.faces.end() && it->first.occurrence == i; ++it)
                overrides[QString::number(it->first.face)] = it->second.name(QColor::HexArgb);
            if (!overrides.isEmpty()) node["faces"] = overrides;
        }
        nodes.append(node);
    }
    QByteArray page = resource("page");
    page.replace("<!--STYLE-->", resource("style"));
    page.replace("<!--SCRIPT-->", resource("script"));
    page.replace("<!--CODEC-->", resource("codec"));
    if (page.contains("<!--WORKBOOK-->")) page.replace("<!--WORKBOOK-->", resource("workbook"));
    const QByteArray marker = "<!--MODEL-->";
    const auto split = page.indexOf(marker);
    if (split < 0) throw std::runtime_error("HTML 查看器模板不完整");
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) throw std::runtime_error(file.errorString().toStdString());
    const auto write = [&](const QByteArray& bytes) { writeBytes(file,bytes); };
    write(page.first(split));
    QStringList diagnostics;
    if (progress) progress(-1,QStringLiteral("读取工程标注…"));
    QJsonObject metadata{{"format",2},{"title", source.completeBaseName()}, {"nodes", nodes}, {"units",doc.sourceUnits},
                         {"pmi",annotations(scene,diagnostics,cancel)}};
    QByteArray payload = jsonText(metadata);
    payload.chop(1);
    write(payload);
    write(",\"meshes\":[");
    bool hasGeometry=false;
    const int end=attachments.pdfPath.isEmpty() && attachments.dxfPath.isEmpty() ? 98 : 90;
    for (size_t i = 0; i < definitions.size(); ++i) {
        const auto report=[&](int percent,const QString& phase) {
            if (!progress) return;
            const int overall=percent<0 ? -1 : 2+int((end-2)*(i+percent/100.)/definitions.size());
            progress(overall,QStringLiteral("零件 %1/%2 · %3").arg(i+1).arg(definitions.size()).arg(phase));
        };
        report(0,QStringLiteral("准备几何"));
        checkCancel(cancel);
        if (i) write(",");
        const auto mesh=partMesh(doc.parts.at(definitions[i]),cancel,diagnostics,hasGeometry,report);
        write(jsonText(mesh));
    }
    if (!hasGeometry) throw std::runtime_error("导出范围内没有可显示的几何。");
    write("],\"diagnostics\":");
    write(QJsonDocument(QJsonArray::fromStringList(diagnostics)).toJson(QJsonDocument::Compact).replace("<","\\u003c"));
    if (progress) progress(end,QStringLiteral("写入诊断和附件…"));
    writeAttachments(file,attachments,cancel,progress);
    write("}");
    write(page.sliced(split + marker.size()));
    if (progress) progress(99,QStringLiteral("提交 HTML 文件…"));
    checkCancel(cancel);
    if (!file.commit()) throw std::runtime_error(file.errorString().toStdString());
    if (progress) progress(100, QStringLiteral("HTML 模型已导出"));
}

void writeModelHtml(const QString& path, const ExportScene& scene, std::atomic_bool& cancel,
                    const ProgressCallback& progress)
{
    writeInteractiveHtml(path,scene,cancel,progress);
}
}
