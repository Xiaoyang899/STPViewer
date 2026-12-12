#include "drawing_sheet.h"
#include "drawing_geometry.h"
#include "drawing_job.h"
#include <BRep_Builder.hxx>
#include <TopoDS_Compound.hxx>
#include <TopExp_Explorer.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <gp_Pln.hxx>
#include <gp_Torus.hxx>
#include "export_scene.h"
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepAlgoAPI_Cut.hxx>
#include <QApplication>
#include <QCheckBox>
#include <QDir>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDialog>
#include <QLineEdit>
#include <QLabel>
#include <QImage>
#include <QPainter>
#include <QTextBoundaryFinder>
#include <QPushButton>
#include <QSpinBox>
#include <QTimer>
#include <QFile>
#include <QTemporaryDir>
#include <QTransform>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
void require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}
QByteArray read(const QString& path) {
    QFile file(path);
    require(file.open(QIODevice::ReadOnly),"cannot open generated drawing");
    return file.readAll();
}

void checkCharacteristicSymbols(const Stp::DrawingTemplate& form, const QRectF& frame)
{
    // H and T sit in adjacent 4.5 mm rows. The source templates differ
    // slightly in placement, but each diamond is an unfilled 2 x 4 mm outline.
    for (double row : {42.75, 38.25}) {
        const QPointF expected(frame.right()-171.7,frame.bottom()-row);
        int outlines=0;
        for (const auto& line : form.lines) {
            if (line.size()!=5 || !line.isClosed()) continue;
            const auto center=line.boundingRect().center();
            if ((center-expected).manhattanLength()>.2) continue;
            // Leave equal space above and below the stroke, including in DXF
            // readers that render polyline corners with round joins.
            require(std::abs(center.y()-expected.y())<.001,"H/T outline is not centered in its row");
            for (const auto& corner : {QPointF(1,0),QPointF(0,2),QPointF(-1,0),QPointF(0,-2)})
                require(line.contains(center+corner),"incorrect H/T diamond dimensions");
            // Probe a vertical stroke and the white space beside it. Including
            // the diamond in the odd-even fill would invert both samples.
            const bool isH=row==42.75;
            require(form.filledLettering.contains(center+QPointF(isH ? .25 : 0,.3))
                    && !form.filledLettering.contains(center+QPointF(isH ? 0 : .25,.3)),
                    "H/T glyph is missing or reversed");
            ++outlines;
        }
        require(outlines==1,"expected one H/T diamond outline per row");
    }
}
}

int main(int argc,char** argv)
{
    if (argc==4 && QByteArray(argv[1])=="--stp-drawing-worker") {
        QCoreApplication worker(argc,argv);
        return Stp::drawingWorkerMain(worker.arguments().at(2),worker.arguments().at(3).toUInt());
    }
    QApplication app(argc,argv);
    using namespace Stp;
    try {
        auto document=std::make_shared<CadDocument>();
        document->sourcePath=QStringLiteral("测试模型.step");
        PartDefinition part;
        // The bottom of a blind bore supplies genuine hidden edges in elevation.
        // All rear edges of a plain block project onto visible front edges.
        part.shape=BRepAlgoAPI_Cut(BRepPrimAPI_MakeBox(60,24,12).Shape(),
            BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(18,12,5),gp::DZ()),4,15).Shape()).Shape();
        document->parts.push_back(part);
        Occurrence occurrence;
        occurrence.partIndex=0;
        document->occurrences.push_back(occurrence);
        ExportScene scene;
        scene.document=document;
        scene.leaves={0};
        scene.world[0]=gp_Trsf();
        std::atomic_bool cancel{false};
        {
            // The top silhouette of this nearly edge-on quarter torus crosses
            // (4,1). OCCT 7.9 can also fit a spurious loop several metres wide.
            const gp_Ax3 axes(gp::Origin(),gp_Dir(1.e-7,-1.,-2.e-12),gp_Dir(1.,1.e-7,-4.e-12));
            const double pi=std::acos(-1.);
            auto fillet=std::make_shared<CadDocument>();
            fillet->parts.resize(1);
            fillet->parts.front().shape=BRepBuilderAPI_MakeFace(gp_Torus(axes,8.,1.),0.,pi/2,0.,pi).Shape();
            fillet->occurrences.push_back(occurrence);
            auto filletScene=scene;
            filletScene.document=fillet;
            const auto top=makeDrawingViewSubset(filletScene,cancel,{},1).front();
            const QRectF physicalBounds(-.001,-.001,9.002,1.002);
            for(const auto* paths:{&top.visible,&top.hidden})
                for(const auto& path:*paths)
                    for(const auto& point:path)
                        require(physicalBounds.contains(point),"toroidal silhouette escaped its physical bounds");
            bool hasSilhouette=false;
            for(const auto& path:top.visible) {
                for(qsizetype j=1;j<path.size();++j) {
                    const auto& a=path[j-1];
                    const auto& b=path[j];
                    if(std::min(a.x(),b.x())<=4. && std::max(a.x(),b.x())>=4.
                            && std::abs(a.y()-1.)<.002 && std::abs(b.y()-1.)<.002)
                        hasSilhouette=true;
                }
            }
            require(hasSilhouette,"the physical toroidal silhouette is missing");
        }
        {
            auto harness=std::make_shared<CadDocument>();
            harness->parts.resize(1);
            harness->parts[0].shape=BRepBuilderAPI_MakeEdge(gp_Pnt(12,8,10),gp_Pnt(112,8,10)).Shape();
            harness->occurrences.push_back(occurrence);
            ExportScene wireScene=scene;
            wireScene.document=harness;
            const auto wireOptions=defaultDrawingOptions(wireScene);
            const auto fast=makeFastDrawingViews(wireScene,cancel,{});
            const auto exact=makeDrawingViews(wireScene,cancel,{});
            for(const auto* drawing : {&fast,&exact}) {
                const auto sheet=composeDrawingSheet(wireScene,*drawing,wireOptions,0);
                require(std::any_of(sheet.lines.begin(),sheet.lines.end(),[&](const SheetLine& line) {
                    return line.layer==DrawingLayer::Visible && line.points.size()==1
                        && sheet.viewAreas[3].contains(line.points.front());
                }),"right end-on wire view must be a projected point");
            }
            QTemporaryDir output;
            QString error;
            require(writeDrawingPdf(output.filePath("wire.pdf"),wireScene,exact,wireOptions,&error)
                && writeDrawingDxf(output.filePath("wire.dxf"),wireScene,exact,wireOptions,&error)
                && read(output.filePath("wire.dxf")).contains("0\nPOINT\n"),"end-on wire PDF/DXF export failed");
            auto missing=exact;
            missing[0].visible.clear();
            bool rejected=false;
            try { composeDrawingSheet(wireScene,missing,wireOptions,0); } catch(const std::runtime_error&) { rejected=true; }
            require(rejected,"nondegenerate missing wire view accepted");
        }
        {
            auto source=std::make_shared<CadDocument>();
            auto wire=BRepBuilderAPI_MakeEdge(gp_Pnt(0,0,0),gp_Pnt(1300,0,0)).Shape();
            auto harness=BRepBuilderAPI_MakeEdge(gp_Pnt(0,0,0),gp_Pnt(0,900,0)).Shape();
            BRep_Builder builder;
            TopoDS_Compound mixed;
            builder.MakeCompound(mixed); builder.Add(mixed,part.shape); builder.Add(mixed,wire); builder.Add(mixed,harness);
            const auto datum=BRepBuilderAPI_MakeFace(gp_Pln(gp_Pnt(1000,0,0),gp::DX())).Shape();
            const auto panel=BRepBuilderAPI_MakeFace(gp_Pln(gp_Pnt(0,0,1),gp::DZ()),0,20,0,12).Shape();
            builder.Add(mixed,datum); builder.Add(mixed,panel);
            auto refs=std::make_shared<TopTools_MapOfShape>(); refs->Add(wire); refs->Add(datum);
            source->drawingReferenceShapes=refs;
            source->parts.resize(3);
            source->parts[0].name="Housing"; source->parts[0].shape=mixed;
            source->parts[1].name="Sketch.1"; source->parts[1].shape=wire;
            source->parts[2].name="Harness"; source->parts[2].shape=harness;
            source->occurrences.resize(4);
            source->occurrences[0].children={1,2,3};
            for(int i=1;i<=3;++i) {
                source->occurrences[i].partIndex=i-1;
                source->occurrences[i].parent=0;
            }
            const auto raw=makeExportScene(source,ExportScope::Whole,{},{},{});
            auto clean=raw;
            prepareDrawingScene(clean,cancel);
            require(raw.leaves.size()==3 && raw.bom.size()==3,"filtered original scene");
            require(clean.leaves==std::vector<int>({1,3}) && clean.bom.size()==2,"incorrect drawing BOM");
            TopExp_Explorer freeEdges(drawingShape(clean,0),TopAbs_EDGE,TopAbs_FACE);
            require(freeEdges.More() && freeEdges.Current().IsSame(harness),"real wiring lost");
            freeEdges.Next();
            require(!freeEdges.More(),"source sketch still present");
            bool keptPanel=false;
            for (TopExp_Explorer it(drawingShape(clean,0),TopAbs_FACE);it.More();it.Next()) {
                require(!it.Current().IsSame(datum),"source construction plane retained");
                keptPanel |= it.Current().IsSame(panel);
            }
            require(keptPanel,"physical surface part removed");
            require(drawingShape(clean,2).IsSame(harness),"pure wire part lost");
        }
        auto views=makeDrawingViews(scene,cancel,{});
        for(const auto& v:views) require(!v.visible.isEmpty(),"missing projected geometry");
        auto options=defaultDrawingOptions(scene);
        require(options.title==QStringLiteral("测试模型") && options.paper==3 && !options.date.isEmpty(),"title defaults");
        // A3 has 390 mm of available horizontal space. Two equal-width views
        // and a 4 mm gap will fit exactly when each outline is 193 mm wide.
        for (const auto& [width,expected] : std::initializer_list<std::pair<double,double>>{
                 {7.7,25.},{36.,5.},{70.,2.5},{100.,1.},{193.,1.},
                 {193.001,1./1.5},{289.5,1./1.5},{314.,.5},{410.,.4},
                 {500.,1./3},{650.,.25},{800.,.2},{970.,1./6},{1250.,.1},{2900.,.05}}) {
            DrawingViews rectangles;
            for (auto& view : rectangles)
                view.visible.append(QPolygonF(QRectF(0.,0.,width,width/50.)));
            const auto fitted=composeDrawingSheet(scene,rectangles,options,0);
            require(std::abs(fitted.scale-expected)<1.e-10,"incorrect largest standard drawing scale");
        }
        {
            auto assembly=scene;
            assembly.assembly=true;
            for (int i=0;i<12;++i) assembly.bom.push_back({{},QStringLiteral("组件 %1").arg(i+1),{},1});
            auto format=defaultDrawingOptions(assembly);
            require(format.paper==-1 && !format.scale,"assembly must start in automatic sizing mode");
            DrawingViews sample;
            auto rectangle=[&](int index,double width,double height) {
                sample[index].visible={QPolygonF(QRectF(0,0,width,height))};
            };
            rectangle(0,421,434);
            rectangle(1,445,312);
            rectangle(2,421,140);
            rectangle(3,434,140);
            const auto automatic=composeDrawingSheet(assembly,sample,format,0);
            require(automatic.paper==2 && qFuzzyCompare(automatic.scale,.4),"large assembly should use A2 1:2.5");
            const auto next=composeDrawingSheet(assembly,sample,format,1);
            require(next.paper==automatic.paper && next.scale==automatic.scale && next.lines.isEmpty(),
                    "BOM continuation did not inherit the main sheet");
            format.paper=3;
            require(qFuzzyCompare(composeDrawingSheet(assembly,sample,format,0).scale,.2),"manual A3 override lost");
            format.scale=.4;
            bool tooLarge=false;
            try { composeDrawingSheet(assembly,sample,format,0); }
            catch (const std::runtime_error& error) {
                const auto message=QString::fromUtf8(error.what());
                tooLarge=message.contains("A3") && message.contains(QStringLiteral("最大可用比例"));
            }
            require(tooLarge,"manual scale overflow was silently accepted");
            format.paper=-1;
            require(composeDrawingSheet(assembly,sample,format,0).paper==2,"fixed scale did not escalate paper");
            format.scale=.1;
            const auto reduced=composeDrawingSheet(assembly,sample,format,0);
            require(reduced.paper==3 && reduced.scale==.1,"manual reduction ignored");
            format.scale=1./3.7;
            const auto custom=composeDrawingSheet(assembly,sample,format,0);
            require(custom.paper==2 && custom.scale==format.scale && drawingScaleText(custom.scale)=="1:3.7",
                    "custom uniform ratio was snapped to a standard value");
            format.scale=0.;
            rectangle(0,120,20);
            rectangle(1,55,20);
            rectangle(2,120,20);
            rectangle(3,55,20);
            require(composeDrawingSheet(assembly,sample,format,0).paper==3,"120 mm is an inclusive threshold");
            rectangle(0,119.99,20);
            rectangle(2,119.99,20);
            require(composeDrawingSheet(assembly,sample,format,0).paper==2,"sub-threshold view did not escalate");
            rectangle(1,2000,20);
            require(composeDrawingSheet(assembly,sample,format,0).paper==0,"automatic sizing must stop at A0");
            rectangle(1,55,20);
            sample[3].hidden={QPolygonF{QPointF(0,0),QPointF(150,20)}};
            format.paper=3;
            const auto hiddenOff=composeDrawingSheet(assembly,sample,format,0);
            format.hiddenLines=true;
            const auto hiddenOn=composeDrawingSheet(assembly,sample,format,0);
            require(hiddenOff.scale==hiddenOn.scale && hiddenOff.viewAreas==hiddenOn.viewAreas,
                    "changing hidden-line visibility moved the views");
            for (const auto& line:hiddenOn.lines)
                for (const auto& pt:line.points)
                    require(pt.x()+.175+.095<=210-4,"visible or hidden ink reached the table column");
        }
        options.title=QStringLiteral("部件 中文 A-42");
        options.author=QStringLiteral("测试员");
        options.date=QStringLiteral("2026-11-18");
        options.number="ABC-42"; options.revision="R2";
        for (bool assembly : {false,true}) {
            scene.assembly=assembly;
            for (int i=0;i<4;++i) {
                options.paper=i;
                const auto sheet=composeDrawingSheet(scene,views,options,0);
                require(sheet.form->fills.size()>100 && sheet.form->lines.size()>30,"template missing vectors");
                require(!sheet.lines.isEmpty() && sheet.size.width()>sheet.size.height(),"drawing orientation");
                const double margin=i<2?20:10;
                const QRectF frame(margin,margin,sheet.size.width()-2*margin,sheet.size.height()-2*margin);
                checkCharacteristicSymbols(*sheet.form,frame);
                const QRectF brandingCell(frame.right()-49.9, frame.bottom()-53.9, 49.8, 17.8);
                for (const auto& path : sheet.form->fills)
                    require(!brandingCell.contains(path.boundingRect()), "brand artwork in public title block");
                const QRectF title(frame.right()-300,frame.bottom()-54,300,54);
                const QRectF bom(frame.right()-200,frame.bottom()-147,200,147);
                for (int view=0;view<4;++view) {
                    auto footprint=sheet.viewAreas[view];
                    require(frame.contains(footprint),"view/label reaches outside frame");
                    if (assembly) require(footprint.right()<=bom.left()-4,"view or caption above BOM column");
                    require(!title.intersects(footprint) && (!assembly || !bom.intersects(footprint)),"template collision");
                    for(int prev=0;prev<view;++prev)
                        require(!footprint.intersects(sheet.viewAreas[prev]),"view collision");
                }
                require(qAbs(sheet.viewAreas[0].center().x()-sheet.viewAreas[2].center().x())<1.e-7,"projection x alignment");
                require(qAbs(sheet.viewAreas[2].center().y()-sheet.viewAreas[3].center().y())<1.e-7,"projection y alignment");
                for(const auto& line:sheet.lines) require(line.layer!=DrawingLayer::Hidden,"default line visibility");
            }
        }
        for(int i=0;i<12;++i) scene.bom.push_back({QStringLiteral("P-%1").arg(i),QStringLiteral("支架 %1").arg(i),"AL",2});
        require(drawingPageCount(scene)==2,"missing BOM continuation");
        {
            auto longNames=scene;
            const ExportBomRow longRow{QStringLiteral("Copy (1) of Power Distribution_Training_500uF_V02_1_Duplicated_15"),
                QStringLiteral("母线电容总成负极高压连接器支架及防护组件_左侧及右侧共用件"),
                QStringLiteral("PA66-GF30_阻燃改性玻纤增强聚酰胺_耐热等级_150°C"),7};
            longNames.bom[10]=longRow;
            longNames.bom[11]=longRow;
            for (int paper=0;paper<4;++paper) {
                auto paperOptions=options;
                paperOptions.paper=paper;
                for (int page=0;page<2;++page) {
                    const auto output=composeDrawingSheet(longNames,views,paperOptions,page);
                    const double margin=paper<2 ? 20 : 10;
                    const double right=output.size.width()-margin;
                    const double y=output.size.height()-margin-68-(page ? 0 : 70)-7;
                    const auto checkLines=[&](double offset,const QString& source) {
                        const QRectF cell(right-offset,y,37.5,7);
                        QVector<SheetText> lines;
                        for (const auto& t:output.texts)
                            if (cell.contains(t.rect.center())) lines.append(t);
                        require(lines.size()==2 && lines[0].value+lines[1].value==source,
                                "BOM wrapping lost text or added a physical row");
                        require(cell.contains(lines[0].rect) && cell.contains(lines[1].rect)
                            && lines[0].rect.bottom()<lines[1].rect.top()
                            && lines[0].height==lines[1].height && lines[0].height>0 && lines[0].height<2.6,
                            "multiline BOM text escaped its cell or used inconsistent heights");
                        QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme,source);
                        finder.setPosition(lines[0].value.size());
                        require(finder.isAtBoundary(),"BOM wrap split a grapheme cluster");
                    };
                    checkLines(187.5,longRow.number);
                    checkLines(150,longRow.name);
                    checkLines(87.5,longRow.material);
                    require(std::count_if(output.texts.begin(),output.texts.end(),[&](const SheetText& t) {
                        return QRectF(right-112.5,y,25,7).contains(t.rect.center()) && t.value=="7";
                    })==1,"BOM quantity repeated on a second line");
                }
            }
            longNames.bom.removeLast();
            require(drawingPageCount(longNames)==1,"11 long BOM entries must fit on the first page");
        }
        auto continuation=composeDrawingSheet(scene,views,options,1);
        require(std::any_of(continuation.texts.begin(),continuation.texts.end(),[](const auto& t){return t.value=="P-11";}),"last BOM line missing");
        options.hiddenLines=true;
        auto sheet=composeDrawingSheet(scene,views,options,0);
        require(std::any_of(sheet.lines.begin(),sheet.lines.end(),[](const auto& l){return l.layer==DrawingLayer::Hidden;}),"missing hidden edges");
        QTemporaryDir temp;
        const QString dir=argc>1 ? QString::fromLocal8Bit(argv[1]):temp.path();
        require(QDir().mkpath(dir),"cannot create test directory");
        QString error;
        const auto pdf=dir+"/four-views.pdf", dxf=dir+"/four-views.dxf";
        if (!writeDrawingPdf(pdf,scene,views,options,&error) || !writeDrawingDxf(dxf,scene,views,options,&error))
            throw std::runtime_error(error.toStdString());
        const auto bytes=read(dxf);
        require(read(pdf).startsWith("%PDF"),"invalid PDF header");
        require(bytes.contains("Sheet2\n") && bytes.contains("0\nLAYOUT\n") && bytes.contains("P-11\n") &&
                bytes.contains(options.title.toUtf8()) && bytes.contains(options.date.toUtf8()) && bytes.contains("1\nR2\n") &&
                !bytes.contains("#Records") && !bytes.contains("@record"),"missing DXF layout or editable values");
        {
            const QRect viewport(30,40,370,160);
            const QRectF paper(-50,-25,1260,891);
            auto render=[&](QRectF clip) {
                QImage image(700,460,QImage::Format_RGB32);
                image.fill(Qt::magenta);
                QPainter painter(&image);
                paintDrawingSheet(painter,sheet,paper,clip);
                painter.end();
                return image;
            };
            const auto full=render({});
            const auto cropped=render(viewport);
            const auto interior=viewport.adjusted(1,1,-1,-1);
            require(full.copy(interior)==cropped.copy(interior)
                    && cropped.pixelColor(0,0)==QColor(Qt::magenta),"preview crop changed visible geometry");
        }
        for (auto writer:{&writeDrawingPdf,&writeDrawingDxf}) {
            const auto path=temp.filePath(writer==&writeDrawingPdf ? "progress.pdf" : "progress.dxf");
            const QByteArray prior("prior contents");
            QFile previous(path);
            require(previous.open(QIODevice::WriteOnly) && previous.write(prior)==prior.size(),"cannot seed drawing target");
            previous.close();
            for (int stop:{30,99,101}) {
                std::atomic_bool abort=false;
                int last=-1;
                bool afterCommit=false,valid=true;
                const bool ok=writer(path,scene,views,options,&error,&abort,[&](int percent,const QString& text) {
                    valid=valid && percent>=last && percent<=100 && !text.isEmpty();
                    if (percent==100) afterCommit=read(path)!=prior;
                    if (percent>=stop) abort=true;
                    last=percent;
                });
                require(valid && last>0,"invalid drawing export progress");
                if (stop<100)
                    require(!ok && last<100 && error.contains(QStringLiteral("取消")) && read(path)==prior,
                            "cancelled drawing export damaged the destination");
                else
                    require(ok && error.isEmpty() && last==100 && afterCommit,"drawing completion before commit");
            }
        }
        // Use the same nested dialogs and edit widgets a desktop user operates.
        bool titleSurvived=false,attachConfirmed=false,invalidBlocked=false;
        QTimer::singleShot(0,&app,[&] {
            auto* dialog=qobject_cast<QDialog*>(app.activeModalWidget());
            if (!dialog) return;
            auto* paper=dialog->findChild<QComboBox*>("drawingPaper");
            auto* scale=dialog->findChild<QComboBox*>("drawingScale");
            auto* confirm=dialog->findChild<QPushButton*>("confirmAttachDrawing");
            QPushButton* edit=nullptr;
            for(auto* b:dialog->findChildren<QPushButton*>())
                if(b->text()==QStringLiteral("编辑标题栏…")) edit=b;
            if(paper && scale && edit && confirm) {
                QTimer::singleShot(0,&app,[&] {
                    auto* editor=qobject_cast<QDialog*>(app.activeModalWidget());
                    if(!editor) return;
                    auto fields=editor->findChildren<QLineEdit*>();
                    if(fields.size()!=5){editor->reject(); return;}
                    fields.front()->setText(QStringLiteral("编辑后图名"));
                    fields.at(3)->setText(QStringLiteral("设计员"));
                    fields.at(4)->setText(QStringLiteral("2026-10-12"));
                    editor->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
                });
                edit->click();
                paper->setCurrentIndex(paper->findData(2));
                dialog->findChild<QSpinBox*>()->setValue(2);
                scale->setCurrentIndex(scale->findData(500.));
                auto* feedback=dialog->findChild<QLabel*>("drawingLayoutMessage");
                invalidBlocked=!confirm->isEnabled() && feedback->text().contains(QStringLiteral("最大可用比例"));
                scale->setEditText("1:0");
                invalidBlocked=invalidBlocked && !confirm->isEnabled();
                scale->setEditText("0.25");
                auto* actual=dialog->findChild<QLabel*>("drawingActualFormat");
                invalidBlocked=invalidBlocked && confirm->isEnabled() && actual->text().contains("1:4");
                scale->setEditText("1:3.7");
                dialog->findChild<QCheckBox*>()->setChecked(true);
                QTimer::singleShot(0,&app,[&] {
                    auto* editor=qobject_cast<QDialog*>(app.activeModalWidget());
                    if(!editor) return;
                    auto fields=editor->findChildren<QLineEdit*>();
                    titleSurvived=fields.size()==5 && fields.front()->text()==QStringLiteral("编辑后图名")
                        && fields.at(3)->text()==QStringLiteral("设计员") && fields.at(4)->text()==QStringLiteral("2026-10-12");
                    editor->reject();
                });
                edit->click();
                confirm->click();
            }
            dialog->accept();
        });
        showDrawingDialog(nullptr,scene,views,{},[&](const DrawingViews& exact,const DrawingOptions& selected) {
            attachConfirmed=selected.paper==2 && qFuzzyCompare(selected.scale,1./3.7) && selected.hiddenLines
                && selected.title==QStringLiteral("编辑后图名") && exact[0].visible==views[0].visible;
        });
        require(titleSurvived,"title lost after changing paper or title editor inaccessible");
        require(invalidBlocked && attachConfirmed,"HTML attachment did not honor the validated drawing choices");

        // Force a scale which fits the provisional outlines but not the real
        // solid. Exact completion must preserve the settings and allow recovery.
        auto provisional=views;
        for (auto& view:provisional) {
            view.hidden.clear();
            for (auto& line:view.visible) line=QTransform::fromScale(.1,.1).map(line);
        }
        bool previewBlocked=false,overflowBlocked=false,recovered=false;
        QTimer timeout;
        timeout.setSingleShot(true);
        QObject::connect(&timeout,&QTimer::timeout,&app,[&] {
            if (auto* dialog=qobject_cast<QDialog*>(app.activeModalWidget())) dialog->reject();
        });
        timeout.start(30000);
        QTimer::singleShot(0,&app,[&] {
            auto* dialog=qobject_cast<QDialog*>(app.activeModalWidget());
            auto* paper=dialog->findChild<QComboBox*>("drawingPaper");
            auto* scale=dialog->findChild<QComboBox*>("drawingScale");
            paper->setCurrentIndex(paper->findData(3));
            scale->setCurrentIndex(scale->findData(5.));
            previewBlocked=!dialog->findChild<QPushButton*>("confirmAttachDrawing")->isEnabled();
        });
        showDrawingDialog(nullptr,scene,provisional,[&](const DrawingViews&) {
            auto* dialog=qobject_cast<QDialog*>(app.activeModalWidget());
            QTimer::singleShot(0,dialog,[&,dialog] {
                auto* confirm=dialog->findChild<QPushButton*>("confirmAttachDrawing");
                auto* scale=dialog->findChild<QComboBox*>("drawingScale");
                overflowBlocked=!confirm->isEnabled() && scale->currentData().toDouble()==5.;
                scale->setCurrentIndex(scale->findData(1.));
                confirm->click();
                dialog->reject();
            });
        },[&](const DrawingViews& exact,const DrawingOptions& selected) {
            recovered=selected.paper==3 && selected.scale==1. && !exact[2].hidden.empty();
        });
        timeout.stop();
        require(previewBlocked && overflowBlocked && recovered,"exact preview handoff lost paper, ratio or attachment state");
        return 0;
    } catch (const std::exception& e) {
        std::cerr<<e.what()<<'\n'; return 1;
    }
}
