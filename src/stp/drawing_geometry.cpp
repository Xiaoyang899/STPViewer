#include "drawing_geometry.h"

#include <BRep_Builder.hxx>
#include <STEPCAFControl_Reader.hxx>
#include <StepData_StepModel.hxx>
#include <StepRepr_ConstructiveGeometryRepresentationRelationship.hxx>
#include <StepRepr_Representation.hxx>
#include <StepRepr_ShapeRepresentationRelationship.hxx>
#include <StepShape_GeometricSet.hxx>
#include <StepShape_GeometricSetSelect.hxx>
#include <StepGeom_Curve.hxx>
#include <StepGeom_Point.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Iterator.hxx>
#include <TransferBRep.hxx>
#include <Transfer_TransientProcess.hxx>
#include <XSControl_WorkSession.hxx>
#include <XSControl_TransferReader.hxx>
#include <QRegularExpression>
#include <algorithm>
#include <set>
#include <stdexcept>

namespace Stp {
namespace {
void checkCancel(const std::atomic_bool& cancel)
{
    if (cancel.load()) throw std::runtime_error("操作已取消");
}

bool hasFaces(const TopoDS_Shape& s)
{
    return !s.IsNull() && TopExp_Explorer(s,TopAbs_FACE).More();
}

bool namedConstruction(const QString& name)
{
    // Match CAD feature names, not substrings of actual part names.
    static const QRegularExpression pattern(QStringLiteral(
        "^(?:sketch|construction(?: geometry| line| curve| point)?|reference (?:axis|plane|line|point)|"
        "datum(?: axis| plane| point)?|axis system|草图|辅助(?:几何|线|曲线|点|平面)|基准(?:轴|面|点)|坐标系)"
        "(?:[ ._#-]*[0-9]+)?$"),QRegularExpression::CaseInsensitiveOption);
    return pattern.match(name.trimmed()).hasMatch();
}

bool isReferenceSet(const Handle(StepRepr_Representation)& rep, bool supplemental)
{
    if (rep.IsNull() || !rep->NbItems()) return false;
    // A separate GeometricSet of CAD-generated points/joins supplementing a BRep
    // is different from the product's own geometric wireframe representation.
    static const QRegularExpression generated(QStringLiteral("^(?:Join|Line|Point|接合|直线|点)\\.[0-9]+$"),
                                               QRegularExpression::CaseInsensitiveOption);
    for (int i=1;i<=rep->NbItems();++i) {
        const auto set=Handle(StepShape_GeometricSet)::DownCast(rep->ItemsValue(i));
        if (set.IsNull() || !set->NbElements()) return false;
        for (int j=1;j<=set->NbElements();++j) {
            const auto item=Handle(StepRepr_RepresentationItem)::DownCast(set->ElementsValue(j).Value());
            if (item.IsNull() || (!item->IsKind(STANDARD_TYPE(StepGeom_Curve))
                && !item->IsKind(STANDARD_TYPE(StepGeom_Point))) || item->Name().IsNull()) return false;
            const QString name=QString::fromUtf8(item->Name()->ToCString()).trimmed();
            if (!namedConstruction(name) && !(supplemental && generated.match(name).hasMatch())) return false;
        }
    }
    return true;
}

void rememberReference(const TopoDS_Shape& s, TopTools_MapOfShape& references, bool constructiveRepresentation=false)
{
    if (s.IsNull()) return;
    if (hasFaces(s)) {
        // OCCT transfers construction AXIS2_PLACEMENT_3D as an unbounded plane
        // face. Its representation relationship explicitly identifies its purpose.
        if (!constructiveRepresentation || TopExp_Explorer(s,TopAbs_SOLID).More()) return;
        references.Add(s.Located(TopLoc_Location()));
        if (s.ShapeType()==TopAbs_COMPOUND)
            for (TopoDS_Iterator it(s,false,false);it.More();it.Next())
                rememberReference(it.Value(),references,true);
        return;
    }
    references.Add(s.Located(TopLoc_Location()));
    // XDE can expand STEP geometric sets into separate definitions, replacing
    // wrapper compounds. The transferred edges retain their local TShape identity.
    for (const auto type : {TopAbs_EDGE,TopAbs_VERTEX})
        for (TopExp_Explorer it(s,type); it.More(); it.Next())
            references.Add(it.Current().Located(TopLoc_Location()));
}

TopoDS_Shape withoutReferences(const TopoDS_Shape& s,const TopTools_MapOfShape& references)
{
    if (s.IsNull()) return {};
    // Solids, shells, and faces carry their own mandatory boundary topology.
    if (s.ShapeType()==TopAbs_SOLID || s.ShapeType()==TopAbs_COMPSOLID) return s;
    if (references.Contains(s.Located(TopLoc_Location()))) return {};
    if (s.ShapeType()==TopAbs_SHELL || s.ShapeType()==TopAbs_FACE) return s;
    if (s.ShapeType()!=TopAbs_COMPOUND && s.ShapeType()!=TopAbs_WIRE) return s;
    bool changed=false;
    std::vector<TopoDS_Shape> retained;
    for (TopoDS_Iterator it(s,false,false); it.More(); it.Next()) {
        const auto child=withoutReferences(it.Value(),references);
        if (!child.IsEqual(it.Value())) changed=true;
        if (!child.IsNull()) retained.push_back(child);
    }
    if (!changed) return s;
    if (retained.empty()) return {};
    // A wire cut by removing construction edges can become disconnected.
    // A compound accurately preserves the remaining components in that case.
    BRep_Builder b;
    TopoDS_Compound compound;
    b.MakeCompound(compound);
    for (const auto& child:retained) b.Add(compound,child);
    return compound.Located(s.Location()).Oriented(s.Orientation());
}
}

void collectDrawingReferences(CadDocument& doc,const STEPCAFControl_Reader& reader,std::atomic_bool& cancel)
{
    const auto process=reader.Reader().WS()->TransferReader()->TransientProcess();
    if (process.IsNull()) return;
    auto references=std::make_shared<TopTools_MapOfShape>();
    struct Relation {
        Handle(StepRepr_ShapeRepresentationRelationship) relation;
        TopoDS_Shape shape;
    };
    std::vector<Relation> wireRelations;
    std::set<const Standard_Transient*> bodyOwners;
    for (int i=1;i<=process->NbMapped();++i) {
        checkCancel(cancel);
        const auto& entity=process->Mapped(i);
        const auto relation=Handle(StepRepr_ShapeRepresentationRelationship)::DownCast(entity);
        if (!relation.IsNull()) {
            const auto shape=TransferBRep::ShapeResult(process->MapItem(i));
            if (hasFaces(shape)) {
                bodyOwners.insert(relation->Rep1().get());
                bodyOwners.insert(relation->Rep2().get());
            } else if (!shape.IsNull()) wireRelations.push_back({relation,shape});
        } else if (entity->IsKind(STANDARD_TYPE(StepRepr_ConstructiveGeometryRepresentationRelationship))) {
            rememberReference(TransferBRep::ShapeResult(process->MapItem(i)),*references,true);
        } else if (entity->IsKind(STANDARD_TYPE(StepGeom_Curve)) || entity->IsKind(STANDARD_TYPE(StepGeom_Point))) {
            const auto item=Handle(StepRepr_RepresentationItem)::DownCast(entity);
            if (!item->Name().IsNull() && namedConstruction(QString::fromUtf8(item->Name()->ToCString())))
                rememberReference(TransferBRep::ShapeResult(process->MapItem(i)),*references);
        }
    }
    for (const auto& [relation,shape]:wireRelations) {
        if (isReferenceSet(relation->Rep2(),bodyOwners.count(relation->Rep1().get()))
            || isReferenceSet(relation->Rep1(),bodyOwners.count(relation->Rep2().get())))
            rememberReference(shape,*references);
    }
    if (!references->IsEmpty()) doc.drawingReferenceShapes=std::move(references);
}

const TopoDS_Shape& drawingShape(const ExportScene& scene,int partIndex)
{
    const auto it=scene.drawingShapes.find(partIndex);
    return it==scene.drawingShapes.end()?scene.document->parts.at(partIndex).shape:it->second;
}

void prepareDrawingScene(ExportScene& scene,std::atomic_bool& cancel)
{
    checkCancel(cancel);
    const auto& doc=*scene.document;
    std::set<int> inspected;
    std::set<int> excluded;
    for (int id:scene.leaves) {
        checkCancel(cancel);
        const auto& node=doc.occurrences.at(id);
        const auto& part=doc.parts.at(node.partIndex);
        if (doc.drawingReferenceShapes && inspected.insert(node.partIndex).second) {
            const auto filtered=withoutReferences(part.shape,*doc.drawingReferenceShapes);
            if (!filtered.IsEqual(part.shape)) scene.drawingShapes[node.partIndex]=filtered;
        }
        const auto& shape=drawingShape(scene,node.partIndex);
        if (shape.IsNull() || ((!hasFaces(shape)) && (namedConstruction(part.name) || namedConstruction(node.name))))
            excluded.insert(id);
    }
    if (excluded.empty()) return;
    scene.leaves.erase(std::remove_if(scene.leaves.begin(),scene.leaves.end(),[&](int id){
        return excluded.count(id)!=0;
    }),scene.leaves.end());
    if (scene.leaves.empty()) throw std::runtime_error("所选范围仅包含辅助几何，没有可出图的模型。");
    std::vector<bool> included(doc.occurrences.size());
    for (int id:scene.leaves) included[id]=true;
    for (size_t i=included.size();i-->0;)
        if (included[i] && doc.occurrences[i].parent>=0) included[doc.occurrences[i].parent]=true;
    scene.roots.erase(std::remove_if(scene.roots.begin(),scene.roots.end(),[&](int id){
        return !included.at(id);
    }),scene.roots.end());
    for (int id:excluded) scene.world.erase(id);
    rebuildExportBom(scene);
}
}
