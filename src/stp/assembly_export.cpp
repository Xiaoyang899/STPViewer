#include "assembly_export.h"
#include "part_export.h"
#include <BRep_Builder.hxx>
#include <BRepBuilderAPI_Copy.hxx>
#include <XCAFDoc_ColorTool.hxx>
#include <XCAFDoc_VisMaterialTool.hxx>
#include <DESTEP_Parameters.hxx>
#include <IFSelect_ReturnStatus.hxx>
#include <STEPCAFControl_Writer.hxx>
#include "step_transfer_progress.h"
#include <TDataStd_Name.hxx>
#include <TDF_LabelDataMap.hxx>
#include <XCAFDoc_DocumentTool.hxx>
#include <XCAFDoc_Editor.hxx>
#include <XCAFDoc_ShapeTool.hxx>
#include <XCAFDoc_VisMaterial.hxx>
#include <XCAFDoc_MaterialTool.hxx>
#include <TCollection_HAsciiString.hxx>
#include <TopoDS_Compound.hxx>
#include <TopExp.hxx>
#include <TopTools_IndexedMapOfShape.hxx>
#include <QFileInfo>
#include <QSaveFile>
#include <ostream>
#include <streambuf>
#include <stdexcept>

namespace Stp {
namespace {
void check(std::atomic_bool& cancel) {if(cancel.load())throw std::runtime_error("导出已取消");}
void nameLabel(const TDF_Label& label,const QString& text) {
    TDataStd_Name::Set(label,TCollection_ExtendedString(reinterpret_cast<const Standard_ExtCharacter*>(text.utf16())));
}
class Buffer final:public std::streambuf {
public: Buffer(QSaveFile& f,std::atomic_bool& c):file(f),cancel(c){}
protected:
    std::streamsize xsputn(const char* p,std::streamsize n) override{return cancel.load()?0:file.write(p,n);}
    int_type overflow(int_type c) override {
        if(traits_type::eq_int_type(c,traits_type::eof()))return traits_type::not_eof(c);
        const char b=traits_type::to_char_type(c);return xsputn(&b,1)==1?c:traits_type::eof();
    }
private: QSaveFile& file;std::atomic_bool& cancel;
};
}
Handle(TDocStd_Document) buildPlacedAssembly(const CadDocument& doc,const PlacementEdits& edits,
                                            std::atomic_bool& cancel,const ColorEdits& colors,const ProgressCallback& progress) {
    validatePlacementEdits(doc,edits);validateColorEdits(doc,colors);check(cancel);
    if(doc.xde.IsNull()||doc.occurrences.empty())throw std::runtime_error("没有可导出的装配");
    Handle(TDocStd_Document) target=new TDocStd_Document("BinXCAF");
    XCAFDoc_DocumentTool::Set(target->Main());XCAFDoc_DocumentTool::SetLengthUnit(target,0.001);
    const auto src=XCAFDoc_DocumentTool::ShapeTool(doc.xde->Main());
    const auto dst=XCAFDoc_DocumentTool::ShapeTool(target->Main());
    TDF_LabelDataMap labels;
    std::vector<TDF_Label> parts(doc.parts.size());
    std::map<int,std::map<int,QColor>> faceEdits;
    for(const auto& [key,color]:colors.faces)faceEdits[key.occurrence][key.face]=color;
    std::vector<bool> needsOriginal(doc.parts.size(),false);
    for(size_t i=0;i<doc.occurrences.size();++i){const auto& o=doc.occurrences[i];
        if(o.partIndex>=0&&!colors.count(int(i))&&!faceEdits.count(int(i)))needsOriginal.at(o.partIndex)=true;}
    for(size_t i=0;i<doc.parts.size();++i) {
        const auto& part=doc.parts[i];
        if(progress && i%std::max(size_t(1),doc.parts.size()/20)==0)
            progress(int(20*i/doc.parts.size()),QStringLiteral("建立零件定义 · %1/%2").arg(i+1).arg(doc.parts.size()));
        check(cancel);
        if(part.shape.IsNull())throw std::runtime_error("零件缺少精确几何，无法完整导出");
        if(needsOriginal[i])parts[i]=XCAFDoc_Editor::CloneShapeLabel(part.label,src,dst,labels);
    }
    NCollection_DataMap<Handle(XCAFDoc_VisMaterial),Handle(XCAFDoc_VisMaterial)> materials;
    // Includes per-face styles and original part properties, never session supplements.
    for(TDF_LabelDataMap::Iterator it(labels);it.More();it.Next()) {
        check(cancel);
        XCAFDoc_Editor::CloneMetaData(it.Key(),it.Value(),&materials);
    }
    for(size_t i=0;i<parts.size();++i) {
        const auto& p=doc.parts[i];
        if(parts[i].IsNull())continue;
        if(!p.material.isEmpty()||p.densityKgM3)
            XCAFDoc_DocumentTool::MaterialTool(target->Main())->SetMaterial(parts[i],
                new TCollection_HAsciiString(p.material.toUtf8().constData()),new TCollection_HAsciiString(""),
                p.densityKgM3?*p.densityKgM3/1000.:0.,new TCollection_HAsciiString("density"),
                new TCollection_HAsciiString("NUMERIC_MEASURE"));
    }
    const auto colorTool=XCAFDoc_DocumentTool::ColorTool(target->Main());
    const auto visTool=XCAFDoc_DocumentTool::VisMaterialTool(target->Main());
    const auto applyColor=[&](const TDF_Label& label,const QColor& c){
        visTool->UnSetShapeMaterial(label);
        const Quantity_Color rgb(c.redF(),c.greenF(),c.blueF(),Quantity_TOC_sRGB);
        for(auto type:{XCAFDoc_ColorGen,XCAFDoc_ColorSurf,XCAFDoc_ColorCurv}) colorTool->SetColor(label,rgb,type);
    };
    std::map<QString,TDF_Label> styledDefinitions;
    const auto coloredPart=[&](int index,const QColor* color,const std::map<int,QColor>& faces){
        QString signature=QString::number(index)+QLatin1Char(':')+(color?color->name(QColor::HexArgb):QStringLiteral("source"));
        for(const auto& [face,c]:faces)signature+=QStringLiteral("/%1=%2").arg(face).arg(c.name(QColor::HexArgb));
        if(const auto found=styledDefinitions.find(signature);found!=styledDefinitions.end())return found->second;
        const auto& part=doc.parts.at(index);
        // New topology prevents ShapeTool deduplication and color leakage to siblings.
        // Underlying exact surfaces/curves are shared; no tessellation or Boolean cut.
        BRepBuilderAPI_Copy copy(part.shape,false,false);
        const auto label=dst->NewShape();dst->SetShape(label,copy.Shape());
        XCAFDoc_Editor::CloneMetaData(part.label,label,&materials,!color,true,true,!color);
        TDF_LabelSequence subs;src->GetSubShapes(part.label,subs);
        for(int i=1;i<=subs.Length();++i){
            const auto shape=copy.ModifiedShape(src->GetShape(subs(i)));
            if(shape.IsNull())continue;
            const auto sub=dst->AddSubShape(label,shape);
            if(sub.IsNull())continue;
            XCAFDoc_Editor::CloneMetaData(subs(i),sub,&materials,!color,true,true,!color);
            if(color)applyColor(sub,*color);
        }
        if(!part.material.isEmpty()||part.densityKgM3)
            XCAFDoc_DocumentTool::MaterialTool(target->Main())->SetMaterial(label,
                new TCollection_HAsciiString(part.material.toUtf8().constData()),new TCollection_HAsciiString(""),
                part.densityKgM3?*part.densityKgM3/1000.:0.,new TCollection_HAsciiString("density"),
                new TCollection_HAsciiString("NUMERIC_MEASURE"));
        if(color)applyColor(label,*color);
        TopTools_IndexedMapOfShape sourceFaces;TopExp::MapShapes(part.shape,TopAbs_FACE,sourceFaces);
        for(const auto& [number,c]:faces){
            const auto mapped=copy.ModifiedShape(sourceFaces(number));
            if(mapped.IsNull())throw std::runtime_error("无法映射所选面颜色，已停止另存");
            const auto sub=dst->AddSubShape(label,mapped);
            if(sub.IsNull())throw std::runtime_error("无法创建所选面颜色，已停止另存");
            applyColor(sub,c);
        }
        styledDefinitions.emplace(signature,label);return label;
    };
    auto newAssembly=[&](){TopoDS_Compound shape;BRep_Builder().MakeCompound(shape);return dst->AddShape(shape,false);};
    const auto root=newAssembly();nameLabel(root,QFileInfo(doc.sourcePath).completeBaseName()+QStringLiteral("_edited"));
    size_t placed=0;
    std::function<void(int,const TDF_Label&)> append=[&](int index,const TDF_Label& parent){
        if(progress && placed%std::max(size_t(1),doc.occurrences.size()/20)==0)
            progress(20+int(19*placed/doc.occurrences.size()),QStringLiteral("放置装配实例 · %1/%2").arg(placed+1).arg(doc.occurrences.size()));
        ++placed;
        check(cancel);const auto& o=doc.occurrences.at(index);
        // Every assembly occurrence gets its own definition. Shared leaf definitions remain shared.
        // This prevents changing a nested part in one repeated subassembly from moving its siblings.
        const auto color=colors.find(index);
        const auto face=faceEdits.find(index);const std::map<int,QColor> noFaces;
        const auto definition=o.partIndex>=0
            ?(color!=colors.end()||face!=faceEdits.end()?coloredPart(o.partIndex,color==colors.end()?nullptr:&color->second,face==faceEdits.end()?noFaces:face->second):parts.at(o.partIndex)):newAssembly();
        if(o.partIndex<0)XCAFDoc_Editor::CloneMetaData(o.definitionLabel,definition,&materials);
        const gp_Trsf parentWorld=o.parent<0?gp_Trsf():doc.occurrences.at(o.parent).worldTransform;
        const gp_Trsf local=parentWorld.Inverted()*placedWorldTransform(doc,edits,index);
        const auto component=dst->AddComponent(parent,definition,TopLoc_Location(local));
        XCAFDoc_Editor::CloneMetaData(o.label,component,&materials);nameLabel(component,o.name);
        if(color!=colors.end())applyColor(component,color->second);
        for(int child:o.children)append(child,definition);
    };
    for(size_t i=0;i<doc.occurrences.size();++i)if(doc.occurrences[i].parent<0)append(int(i),root);
    dst->UpdateAssemblies();check(cancel);return target;
}
void exportPlacedAssembly(const CadDocument& doc,const PlacementEdits& edits,const QString& path,
                          const ProgressCallback& progress,std::atomic_bool& cancel,const ColorEdits& colors) {
    const QFileInfo outputInfo(path),sourceInfo(doc.sourcePath);
    if(!doc.sourcePath.isEmpty()&&(outputInfo.absoluteFilePath()==sourceInfo.absoluteFilePath()
       ||(outputInfo.exists()&&outputInfo.canonicalFilePath()==sourceInfo.canonicalFilePath())))
        throw std::runtime_error("请另存为新文件，不能覆盖当前导入的 STEP");
    if(progress)progress(0,QStringLiteral("建立调整后的装配…"));
    const auto target=buildPlacedAssembly(doc,edits,cancel,colors,progress);
    STEPCAFControl_Writer writer;writer.SetColorMode(true);writer.SetNameMode(true);
    writer.SetLayerMode(true);writer.SetPropsMode(true);writer.SetMaterialMode(true);
    // Assembly/PMI associations need a separate remapping implementation. Never claim full PMI fidelity.
    writer.SetDimTolMode(false);
    DESTEP_Parameters params;params.WriteSchema=DESTEP_Parameters::WriteMode_StepSchema_AP242DIS;
    params.WriteUnit=UnitsMethods_LengthUnit_Millimeter;
    const auto label=QStringLiteral("转换精确 STEP 几何…");
    Handle(StepTransferProgress) indicator=new StepTransferProgress(cancel,progress,label,40,79);
    if(progress)progress(40,label);
    check(cancel);
    if(!writer.Transfer(target,params,STEPControl_AsIs,nullptr,indicator->Start())) {
        check(cancel);throw std::runtime_error("装配 STEP 转换失败");
    }
    prepareStepMaterialExport(writer);check(cancel);
    QSaveFile file(path);if(!file.open(QIODevice::WriteOnly))throw std::runtime_error(file.errorString().toStdString());
    Buffer buffer(file,cancel);std::ostream stream(&buffer);
    if(progress)progress(-1,QStringLiteral("写入 STEP…"));
    check(cancel);
    const auto status=writer.WriteStream(stream);check(cancel);
    if(status!=IFSelect_RetDone||!stream.good())throw std::runtime_error("STEP 写入失败");
    if(progress)progress(99,QStringLiteral("保存 STEP 文件…"));
    check(cancel);
    if(!file.commit())throw std::runtime_error(file.errorString().toStdString());
    if(progress)progress(100,QStringLiteral("已保存调整后的装配"));
}
} // namespace Stp
