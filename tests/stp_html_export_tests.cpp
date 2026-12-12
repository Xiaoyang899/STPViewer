#include "html_export.h"
#include "export_scene.h"
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRep_Builder.hxx>
#include <TopExp.hxx>
#include <Quantity_Color.hxx>
#include <TopTools_IndexedMapOfShape.hxx>
#include <XCAFDoc_ColorTool.hxx>
#include <XCAFDoc_Dimension.hxx>
#include <XCAFDoc_DimTolTool.hxx>
#include <XCAFDoc_DocumentTool.hxx>
#include <XCAFDoc_ShapeTool.hxx>
#include <XCAFDimTolObjects_DimensionObject.hxx>
#include <QCoreApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtEndian>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
void require(bool condition, const char* reason) { if (!condition) throw std::runtime_error(reason); }
QByteArray readFile(const QString& path)
{
    QFile file(path);
    require(file.open(QIODevice::ReadOnly),"open exported file");
    return file.readAll();
}

QByteArray decodeBlock(const QJsonObject& block, int stride=0)
{
    const auto codec=block["codec"].toString();
    const auto size=block["size"].toInt(-1);
    auto bytes=QByteArray::fromBase64(block["data"].toString().toLatin1());
    if (codec=="raw") {
        require(bytes.size()==size,"raw block length mismatch");
        return bytes;
    }
    require(codec==(stride?QString("delta%1").arg(stride):QString("deflate")),"wrong data block codec");
    const auto prefix=qToBigEndian(quint32(size));
    bytes.prepend(reinterpret_cast<const char*>(&prefix),sizeof(prefix));
    const auto decoded=qUncompress(bytes);
    require(size>0 && decoded.size()==size,"compressed block length mismatch");
    if (!stride) return decoded;
    require(size%(stride*4)==0,"misaligned coordinate buffer");
    const int count=size/(stride*4);
    QByteArray result(size,Qt::Uninitialized);
    for (int lane=0;lane<stride;++lane) {
        quint32 value=0;
        for (int row=0;row<count;++row) {
            quint32 z=0;
            for (int b=3;b>=0;--b)
                z=(z<<8)|quint8(decoded[(4*lane+b)*count+row]);
            value+=(z&1)?~(z>>1):z>>1;
            qToLittleEndian(value,result.data()+4*(row*stride+lane));
        }
    }
    return result;
}

QJsonObject modelData(const QByteArray& bytes)
{
    const QByteArray tag="<script type=\"application/json\" id=\"model\">";
    const auto start=bytes.indexOf(tag)+tag.size(), end=bytes.indexOf("</script>",start);
    const auto json=QJsonDocument::fromJson(bytes.sliced(start,end-start));
    require(json.isObject(),"exported model JSON is missing or malformed");
    auto model=json.object();
    require(model["format"]==2 && bytes.count(tag)==1 && bytes.contains("DecompressionStream")
            && !bytes.contains("<!--CODEC-->"),"missing offline codec or duplicated model");
    QJsonArray meshes;
    for (const auto& value:model["meshes"].toArray()) {
        const auto packed=value.toObject();
        auto attributes=QJsonDocument::fromJson(decodeBlock(packed["attributes"].toObject())).object();
        require(!attributes.isEmpty(),"missing engineering metadata");
        for (const auto* key:{"p","i","edgePoints"}) {
            const int stride=QByteArray(key)=="i"?1:3;
            attributes[key]=QString::fromLatin1(decodeBlock(packed[key].toObject(),stride).toBase64());
        }
        meshes.append(attributes);
    }
    model["meshes"]=meshes;
    return model;
}
Stp::ExportScene fixture()
{
    auto document = std::make_shared<Stp::CadDocument>();
    document->sourcePath = QStringLiteral("中文 装配.step");
    document->xde = new TDocStd_Document("BinXCAF");
    XCAFDoc_DocumentTool::Set(document->xde->Main());
    const auto shapes = XCAFDoc_DocumentTool::ShapeTool(document->xde->Main());
    const auto colors = XCAFDoc_DocumentTool::ColorTool(document->xde->Main());
    const auto part = shapes->AddShape(BRepPrimAPI_MakeBox(20,10,10).Shape(),false);
    TopTools_IndexedMapOfShape faces;
    TopExp::MapShapes(shapes->GetShape(part),TopAbs_FACE,faces);
    colors->SetColor(shapes->AddSubShape(part,faces(2)),Quantity_Color(1.,0.,0.,Quantity_TOC_sRGB),XCAFDoc_ColorSurf);
    TopoDS_Compound assembly;
    BRep_Builder().MakeCompound(assembly);
    const auto root = shapes->AddShape(assembly,false);
    for (int i=0;i<3;++i) {
        gp_Trsf shift; shift.SetTranslation(gp_Vec(i*25,0,0));
        shapes->AddComponent(root,part,TopLoc_Location(shift));
    }
    shapes->UpdateAssemblies(); Stp::rebuildIndex(*document);
    require(document->occurrences.size()==4,"fixture indexing");
    document->occurrences[1].name = QStringLiteral("实例甲 </script>");
    document->occurrences[2].name = QStringLiteral("实例乙");
    document->occurrences[3].name = QStringLiteral("绝不能导出");
    Stp::ColorEdits edits{{2,QColor("#1b9966")}};
    edits.faces[{2,2}]=QColor("#1255ee");
    return Stp::makeExportScene(document,Stp::ExportScope::Visible,{1,2},{},edits);
}

void checkEngineeringData(const QTemporaryDir& dir)
{
    auto doc=std::make_shared<Stp::CadDocument>();
    doc->xde=new TDocStd_Document("BinXCAF");
    XCAFDoc_DocumentTool::Set(doc->xde->Main());
    auto shapes=XCAFDoc_DocumentTool::ShapeTool(doc->xde->Main());
    const auto cylinder=shapes->AddShape(BRepPrimAPI_MakeCylinder(5,12).Shape(),false);
    const auto wire=shapes->AddShape(BRepBuilderAPI_MakeEdge(gp_Pnt(1,2,3),gp_Pnt(4,6,3)),false);
    const auto tool=XCAFDoc_DocumentTool::DimTolTool(doc->xde->Main());
    const auto addDimension=[&](const TDF_Label& owner,const char* name) {
        const auto label=tool->AddDimension();
        Handle(XCAFDimTolObjects_DimensionObject) object=new XCAFDimTolObjects_DimensionObject;
        object->SetSemanticName(new TCollection_HAsciiString(name));
        object->SetType(XCAFDimTolObjects_DimensionType_Location_LinearDistance);
        object->SetValue(12.);
        object->SetPresentation(BRepBuilderAPI_MakeEdge(gp_Pnt(0,0,0),gp_Pnt(0,0,12)),
                                new TCollection_HAsciiString("Source stroke"));
        XCAFDoc_Dimension::Set(label)->SetObject(object);
        tool->SetDimension(owner,label);
        return label;
    };
    addDimension(cylinder,"height");
    addDimension(wire,"excluded dimension");
    const auto shared=addDimension(cylinder,"cross-part dimension");
    tool->SetDimension(cylinder,wire,shared);
    Stp::rebuildIndex(*doc);
    require(doc->parts.size()==2 && doc->parts[0].validSolid,"engineering fixture");
    Stp::setManualMaterial(doc->parts[0],"Steel");
    Stp::setManualDensity(doc->parts[0],"7800");
    doc->diagnostics.append("diagnostic for an excluded occurrence");
    Stp::PlacementEdits placements;
    placements[0].SetTranslation(gp_Vec(50,0,0));
    const auto scene=Stp::makeExportScene(doc,Stp::ExportScope::Selected,{0},placements,{});
    std::atomic_bool cancel=false;
    const auto path=dir.filePath("engineering.html");
    const Stp::HtmlAttachments attachments{dir.filePath("view.pdf"),dir.filePath("view.dxf")};
    const QByteArray pdf=QByteArray("%PDF-")+QByteArray(1048593,'x');
    const QByteArray dxf("0\r\nEOF\r\n");
    const auto save=[](const QString& filename,const QByteArray& data) {
        QFile file(filename);
        require(file.open(QIODevice::WriteOnly) && file.write(data)==data.size(),"attachment fixture");
    };
    save(attachments.pdfPath,pdf);
    save(attachments.dxfPath,dxf);
    Stp::writeInteractiveHtml(path,scene,cancel,{},attachments);
    const auto data=readFile(path);
    require(!data.contains("excluded dimension") && !data.contains("cross-part dimension") &&
            !data.contains("diagnostic for an excluded occurrence"),"out-of-scope PMI or diagnostics leaked");
    const auto payload=modelData(data);
    const auto embedded=payload["attachments"].toObject();
    const auto decode=[&](const char* kind){
        QByteArray result;
        const auto entry=embedded[kind].toObject();
        for (const auto& chunk:entry["blocks"].toArray()) result+=decodeBlock(chunk.toObject());
        require(result.size()==entry["size"].toInteger(),"attachment size mismatch");
        return result;
    };
    const auto pdfBlocks=embedded["pdf"].toObject()["blocks"].toArray();
    const auto dxfBlocks=embedded["dxf"].toObject()["blocks"].toArray();
    require(pdfBlocks.size()==2 && pdfBlocks.first()["codec"]=="deflate" &&
            dxfBlocks.size()==1 && dxfBlocks.first()["codec"]=="raw","attachment block selection");
    require(decode("pdf")==pdf && decode("dxf")==dxf,"attachment bytes did not round-trip");
    const auto node=payload["nodes"].toArray().first().toObject();
    require(node["matrix"].toArray()[12]==50 && node["originalMatrix"].toArray()[12]==0,
            "original and committed positions conflated");
    const auto annotations=payload["pmi"].toArray();
    require(annotations.size()==1 && annotations.first()["verified"].toBool() &&
            annotations.first()["owners"].toArray()==QJsonArray{0} &&
            annotations.first()["lines"].toArray().first().toArray().last()==QJsonArray{0,0,12},
            "source presentation or its association lost");
    const auto mesh=payload["meshes"].toArray().first().toObject();
    const auto props=mesh["props"].toObject();
    const double pi=std::acos(-1.);
    require(props["densitySource"]=="manual" && props["materialSource"]=="manual" &&
            props["material"]=="Steel" && props["density"]==7800 &&
            std::abs(props["volume"].toDouble()-300*pi)<1.e-8 &&
            std::abs(props["mass"].toDouble()-300*pi*7800.e-9)<1.e-9 &&
            std::abs(props["centroid"].toArray()[2].toDouble()-6.)<1.e-8,
            "BRep properties or manual source missing");
    int circles=0, cylinders=0;
    for (const QJsonValue item:mesh["edges"].toArray()) if (item["kind"]=="circle") {
        require(item["radius"]==5 && item["axis"].toArray().size()==3 && item["center"].toArray().size()==3 &&
                std::abs(item["length"].toDouble()-10*pi)<1.e-8,"analytic circle measurements");
        ++circles;
    }
    for (const QJsonValue item:mesh["surfaces"].toArray()) if (item["kind"]=="cylinder") {
        require(item["radius"]==5 && std::abs(item["area"].toDouble()-120*pi)<1.e-8,"cylinder surface");
        ++cylinders;
    }
    require(circles==2 && cylinders==1,"CAD feature count");
    bool failed=false;
    try { Stp::writeInteractiveHtml(path,scene,cancel,{},{attachments.pdfPath,dir.filePath("missing.dxf")}); }
    catch (const std::exception&) { failed=true; }
    require(failed && readFile(path)==data,"failed attachment replaced previous HTML");
    const auto wireScene=Stp::makeExportScene(doc,Stp::ExportScope::Visible,{1},{},{});
    Stp::writeInteractiveHtml(path,wireScene,cancel);
    const auto wireData=modelData(readFile(path))["meshes"].toArray().first().toObject();
    const auto wireEdges=wireData["edges"].toArray();
    require(wireData["faces"].toArray().isEmpty() && wireData["vertices"].toArray().size()==2 &&
            wireEdges.size()==1 && wireEdges.first()["free"].toBool() && wireEdges.first()["kind"]=="line" &&
            std::abs(wireEdges.first()["length"].toDouble()-5.)<1.e-8 &&
            QByteArray::fromBase64(wireData["edgePoints"].toString().toLatin1()).size()==24 &&
            wireData["props"].toObject()["volume"].isNull(),"pure wire or unknown physical quantity");

    // A placeholder in a real STEP assembly is a valid BOM entry. Its empty
    // definition must not discard the geometry of the rest of the assembly.
    TopoDS_Compound placeholder;
    BRep_Builder().MakeCompound(placeholder);
    Stp::PartDefinition part;
    part.name="placeholder";
    part.shape=placeholder;
    doc->parts.push_back(part);
    Stp::Occurrence occurrence;
    occurrence.partIndex=2;
    occurrence.id="placeholder";
    doc->occurrences.push_back(occurrence);
    const auto mixed=Stp::makeExportScene(doc,Stp::ExportScope::Whole,{},{},{});
    Stp::writeInteractiveHtml(path,mixed,cancel);
    const auto mixedData=modelData(readFile(path));
    require(mixedData["nodes"].toArray().size()==3 && mixedData["meshes"].toArray().last()["empty"].toBool(),
            "empty product dropped from assembly or given spurious geometry");
    const auto previous=readFile(path);
    const auto empty=Stp::makeExportScene(doc,Stp::ExportScope::Selected,{2},{},{});
    failed=false;
    try { Stp::writeInteractiveHtml(path,empty,cancel); }
    catch (const std::exception&) {failed=true;}
    require(failed && readFile(path)==previous,"empty selection replaced a usable review");
}
}

int main(int argc,char** argv)
{
    QCoreApplication app(argc,argv);
    try {
        auto scene=fixture();
        std::atomic_bool cancel=false;
        QTemporaryDir tmp;
        const auto path=tmp.filePath(QStringLiteral("共享 视图.html"));
        int last=-1;
        Stp::writeModelHtml(path,scene,cancel,[&](int value,const QString& phase) {
            require(!phase.isEmpty() && value>=-1 && value<=100,"invalid HTML export progress");
            if (value<0) return;
            require(value>=last,"HTML export progress regressed");
            if (value==100) require(QFile::exists(path),"completion reported before atomic commit");
            last=value;
        });
        require(last==100,"no final HTML progress");
        const auto bytes=readFile(path);
        require(bytes.contains("WebGL 2") && !bytes.contains("<!--SCRIPT-->"),"missing viewer");
        require(!bytes.contains(QStringLiteral("绝不能导出").toUtf8()),"excluded occurrence leaked");
        require(!bytes.contains("file:///") && !bytes.contains("<script src="),"external dependency");
        const auto payload=modelData(bytes);
        const auto meshes=payload["meshes"].toArray(), nodes=payload["nodes"].toArray();
        require(meshes.size()==1 && nodes.size()==3,"mesh reuse / ancestor scope");
        require(nodes[1].toObject()["name"].toString()==scene.document->occurrences[1].name,"UTF-8 / script tag escaping");
        require(nodes[2].toObject()["matrix"].toArray()[12].toDouble()==25,"repeated occurrence placement");
        require(nodes[2].toObject()["faces"].toObject()["2"]=="#ff1255ee","per-instance face edit");
        require(nodes[2].toObject()["paint"]=="#ff1b9966","part color edit");
        const auto mesh=meshes[0].toObject();
        require(mesh["faces"].toArray().at(1).toArray().at(2).toString()=="#ffff0000","original face style");
        const auto indices=QByteArray::fromBase64(mesh["i"].toString().toLatin1());
        const auto positions=QByteArray::fromBase64(mesh["p"].toString().toLatin1());
        require(indices.size()==36*4 && positions.size()==24*12,"box triangle and vertex counts");
        require(bytes.contains("\"codec\":\"delta1\"") && bytes.contains("\"codec\":\"delta3\""),
                "index or vertex compression missing");
        for (int off=0;off<indices.size();off+=4)
            require(qFromLittleEndian<quint32>(indices.constData()+off)<24,"invalid restored index");
        for (int off=0;off<positions.size();off+=4) {
            const auto coord=qFromLittleEndian<float>(positions.constData()+off);
            require(coord==0.f || coord==(off%12==0?20.f:10.f),"restored coordinate bits changed");
        }
        require(mesh["edges"].toArray().size()==12 && mesh["vertices"].toArray().size()==8 &&
                mesh["surfaces"].toArray().size()==6 && mesh["surfaces"].toArray().first()["kind"]=="plane",
                "box CAD edges/vertices/planes lost or duplicated");
        checkEngineeringData(tmp);
        bool cancelled=false;
        try {
            Stp::writeModelHtml(path,scene,cancel,[&](int value,const QString&) {
                require(value<100,"cancelled export reached completion");
                if (value==99) cancel=true;
            });
        } catch (const std::exception&) {cancelled=true;}
        require(cancelled && readFile(path)==bytes,"cancel changed previous output");
        if (argc>=2) {
            // Optional export for real-browser validation with a known fixture or supplied STEP.
            cancel=false;
            if (argc>=3) {
                auto source=Stp::loadStep(QString::fromLocal8Bit(argv[2]),{},cancel);
                scene=Stp::makeExportScene(source,Stp::ExportScope::Whole,{},{},{});
            }
            Stp::writeModelHtml(QString::fromLocal8Bit(argv[1]),scene,cancel);
        }
        std::cout<<"PASS: HTML mesh, topology, quantities, scope, PMI, attachments and cancellation\n";
        return 0;
    } catch (const Standard_Failure& e) {std::cerr<<e.GetMessageString()<<'\n';}
      catch (const std::exception& e) {std::cerr<<e.what()<<'\n';}
    return 1;
}
