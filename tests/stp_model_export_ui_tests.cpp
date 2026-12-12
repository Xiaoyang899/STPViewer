#include "stp/document_workspace.h"
#include "stp/main_window.h"
#include "stp/viewer_widget.h"
#include "stp/drawing_job.h"
#include "app/qtopengl_utils.h"
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtEndian>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QTreeWidget>
#include <QToolBar>
#include <QToolButton>
#include <QWheelEvent>
#include <iostream>
#include <stdexcept>
#include <QSurfaceFormat>
#include <QStyleFactory>

namespace {
void require(bool value, const char* message)
{
    if (!value) throw std::runtime_error(message);
}

template<typename Predicate> void waitFor(Predicate ready, const char* error)
{
    QElapsedTimer elapsed;
    elapsed.start();
    while (!ready() && elapsed.elapsed() < 30000) QTest::qWait(20);
    require(ready(),error);
}

QByteArray read(const QString& path)
{
    QFile file(path);
    require(file.open(QIODevice::ReadOnly), "exported file was not readable");
    return file.readAll();
}

// Drive the real modal dialogs while the shell action is running its nested event loop.
void exportFromMenu(QAction* menuAction, Stp::MainWindow* page, const QString& path,
                    bool drawing, int scopeIndex, bool attach = false)
{
    require(menuAction && menuAction->isEnabled(), "active document did not enable the shell action");
    enum class Stage { Scope, Preview, Save, Finish, Done };
    auto stage = Stage::Scope;
    QString error;
    QTimer driver;
    driver.setInterval(25);
    QElapsedTimer elapsed;
    elapsed.start();
    QObject::connect(&driver, &QTimer::timeout, [&]{
        auto dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (elapsed.elapsed()>25000 && error.isEmpty()) {
            const QString modal = dialog ? dialog->windowTitle() : QStringLiteral("none");
            error = QStringLiteral("export dialog timeout at stage %1, active dialog %2, path %3")
                .arg(int(stage)).arg(modal,path);
            for (auto window : QApplication::topLevelWidgets())
                if (window->isVisible()) std::cerr<<window->windowTitle().toStdString()<<" | ";
            std::cerr<<std::endl;
        }
        if (auto message = qobject_cast<QMessageBox*>(dialog)) error = message->text();
        if (!error.isEmpty()) {
            if (dialog) dialog->reject();
            return;
        }
        if (!dialog) return;
        if (stage == Stage::Scope) {
            auto range = dialog->findChild<QComboBox*>("modelExportScope");
            if (!range) return;
            if (dialog->parentWidget() != page || range->currentIndex()!=(drawing ? 1 : 0)
                    || !range->model()->flags(range->model()->index(scopeIndex,0)).testFlag(Qt::ItemIsEnabled)) {
                error = QStringLiteral("incorrect document, scope default or available scope");
                dialog->reject();
                return;
            }
            range->setCurrentIndex(scopeIndex);
            if (attach) {
                auto checkbox = dialog->findChild<QCheckBox*>("attachDrawings");
                if (!checkbox || !checkbox->isVisible() || checkbox->isChecked()) {
                    error = "missing HTML attachment checkbox or incorrect default";
                    dialog->reject();
                    return;
                }
                checkbox->click();
            }
            stage = drawing || attach ? Stage::Preview : Stage::Save;
            dialog->accept();
        } else if (stage == Stage::Preview) {
            if (attach) {
                auto confirm = dialog->findChild<QPushButton*>("confirmAttachDrawing");
                if (confirm && confirm->isEnabled()) {
                    stage = Stage::Save;
                    QTimer::singleShot(0, confirm, &QPushButton::click);
                }
                return;
            }
            for (auto button : dialog->findChildren<QPushButton*>()) {
                if (button->text() != QStringLiteral("导出 PDF…")) continue;
                if (!button->isEnabled()) return; // Exact views can finish after preview opens.
                if (dialog->parentWidget()!=page) {
                    error = QStringLiteral("drawing preview failed to enable PDF export");
                    dialog->reject();
                    return;
                }
                bool partTemplate = false;
                for (auto label : dialog->findChildren<QLabel*>()) partTemplate |= label->text()==QStringLiteral("零件模板");
                if (!partTemplate) {
                    error = QStringLiteral("cube preview used the wrong drawing template");
                    dialog->reject();
                    return;
                }
                auto* preview=dialog->findChild<QWidget*>("drawingPreview");
                auto* zoom=dialog->findChild<QLabel*>("drawingZoom");
                auto* fit=dialog->findChild<QPushButton*>("fitDrawingPreview");
                auto* format=dialog->findChild<QLabel*>("drawingActualFormat");
                if (!preview || !zoom || !fit || !format) {
                    error="missing drawing controls";
                    dialog->reject();
                    return;
                }
                const auto original=format->text();
                const auto at=preview->rect().center();
                QWheelEvent wheel(at,preview->mapToGlobal(at),{},QPoint(0,120),Qt::NoButton,
                                  Qt::NoModifier,Qt::ScrollUpdate,false);
                QApplication::sendEvent(preview,&wheel);
                const bool zoomed=zoom->text()=="115%" && format->text()==original;
                fit->click();
                if (!zoomed || zoom->text()!="100%") {
                    error="preview zoom changed the engineering scale or failed to fit";
                    dialog->reject();
                    return;
                }
                stage = Stage::Save;
                QTimer::singleShot(0, button, &QPushButton::click);
                return;
            }
        } else if (stage == Stage::Save) {
            if (auto destination = qobject_cast<QFileDialog*>(dialog)) {
                destination->setDirectory(QFileInfo(path).absolutePath());
                destination->selectFile(path);
                if (auto editor = destination->findChild<QLineEdit*>("fileNameEdit"))
                    editor->setText(QFileInfo(path).fileName());
                if (destination->selectedFiles().value(0)!=path) {
                    error = QStringLiteral("the file picker selected %1 instead of %2")
                        .arg(destination->selectedFiles().value(0),path);
                    destination->reject();
                    return;
                }
                stage = drawing ? Stage::Finish : Stage::Done;
                QTimer::singleShot(0, dialog, &QDialog::accept);
            }
        } else if (stage == Stage::Finish && QFileInfo::exists(path)) {
            stage = Stage::Done;
            dialog->accept();
        }
    });
    driver.start();
    QTimer::singleShot(0, menuAction, &QAction::trigger);
    waitFor([&]{ return !error.isEmpty() || (stage==Stage::Done && QFileInfo::exists(path) && !page->isBusy()); },
            "export failed to complete");
    driver.stop();
    if (!error.isEmpty()) throw std::runtime_error(error.toStdString());
}
// Optional real-window benchmark. Start the preview clock when the user
// accepts the scope, after STEP import and viewport preparation finish.
int timeDrawing(const QString& input, const QDir& evidence, int exactBudget)
{
    require(QDir().mkpath(evidence.absolutePath()), "cannot create evidence directory");
    Stp::DocumentWorkspace workspace;
    workspace.resize(1280,800);
    workspace.show();
    QElapsedTimer timer;
    timer.start();
    workspace.openFiles({input});
    auto action = workspace.findChild<QAction*>("workspaceGenerateDrawing");
    while (action && !action->isEnabled() && timer.elapsed()<900000) QTest::qWait(20);
    require(action && action->isEnabled(), "model did not finish loading");
    std::cout<<"model_ready_ms "<<timer.elapsed()<<std::endl;
    for (int pass=0; pass<2; ++pass) {
        QTimer driver;
        driver.setInterval(10);
        bool started=false, finished=false;
        qint64 first=-1;
        qint64 lastProgress=0;
        int fileIndex=0;
        enum class SavePhase { Idle, Picker, Writing };
        auto savePhase=SavePhase::Idle;
        qint64 writeStarted=0;
        bool exactSeen=false;
        QString failure;
        QObject::connect(&driver,&QTimer::timeout,[&]{
            auto dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (!dialog) return;
            if (auto box=qobject_cast<QMessageBox*>(dialog)) {
                failure=box->text();
                box->accept();
                return;
            }
            if (!failure.isEmpty()) { dialog->reject(); finished=true; return; }
            if (auto picker=qobject_cast<QFileDialog*>(dialog); picker && savePhase==SavePhase::Picker) {
                const QString name=fileIndex==0 ? QStringLiteral("drawing.pdf") : QStringLiteral("drawing.dxf");
                picker->setDirectory(evidence.absolutePath());
                picker->selectFile(evidence.filePath(name));
                if (auto editor=picker->findChild<QLineEdit*>("fileNameEdit")) editor->setText(name);
                writeStarted=timer.elapsed();
                savePhase=SavePhase::Writing;
                QTimer::singleShot(0,dialog,&QDialog::accept);
                return;
            }
            if (!started && dialog->findChild<QComboBox*>("modelExportScope")) {
                started=true;
                timer.restart();
                dialog->accept();
                return;
            }
            auto stage=dialog->findChild<QLabel*>("drawingProjectionStatus");
            if (!stage) return;
            if (stage->text().contains(QStringLiteral("精确投影未完成"))) {
                failure=stage->text();
                dialog->reject();
                return;
            }
            if (first<0) {
                first=timer.elapsed();
                std::cout<<(pass?"reopen_ms ":"first_preview_ms ")<<first<<" "<<stage->text().toStdString()<<std::endl;
                if (!pass) dialog->grab().save(evidence.filePath("preview.png"));
            }
            if (!pass && timer.elapsed()-lastProgress>=30000) {
                lastProgress=timer.elapsed();
                std::cout<<"progress_ms "<<lastProgress<<" "<<stage->text().toStdString()<<std::endl;
            }
            if (!pass && stage->text()==QStringLiteral("精确投影") && !exactSeen) {
                std::cout<<"exact_ms "<<timer.elapsed()<<std::endl;
                exactSeen=true;
            }
            if (!pass && exactSeen && fileIndex<2) {
                const QString name=fileIndex==0 ? QStringLiteral("drawing.pdf") : QStringLiteral("drawing.dxf");
                if (savePhase==SavePhase::Writing && stage->text()==QStringLiteral("已导出 %1").arg(name)) {
                    std::cout<<name.toStdString()<<"_ms "<<timer.elapsed()-writeStarted<<std::endl;
                    ++fileIndex;
                    savePhase=SavePhase::Idle;
                } else if (savePhase==SavePhase::Idle) {
                    const QString text=fileIndex==0 ? QStringLiteral("导出 PDF…") : QStringLiteral("导出 DXF…");
                    for (auto* button : dialog->findChildren<QPushButton*>())
                        if (button->text()==text) {
                            savePhase=SavePhase::Picker;
                            QTimer::singleShot(0,button,&QPushButton::click);
                            break;
                        }
                }
                return;
            }
            if (exactSeen || timer.elapsed()>=exactBudget*1000 || pass) {
                std::cout<<"close_ms "<<timer.elapsed()<<" "<<stage->text().toStdString()<<std::endl;
                finished=true;
                dialog->accept();
            }
        });
        driver.start();
        QTimer::singleShot(0, action, &QAction::trigger);
        QElapsedTimer watchdog;
        watchdog.start();
        const qint64 watchdogLimit = qint64(exactBudget + 120) * 1000;
        while (!finished && failure.isEmpty() && watchdog.elapsed()<watchdogLimit) QTest::qWait(10);
        driver.stop();
        if (!failure.isEmpty()) throw std::runtime_error(failure.toStdString());
        require(first>=0 && finished,"preview benchmark did not finish");
    }
    return 0;
}

// Exercise the desktop's actual default mesh quality and export menu. Keep the
// import clock separate from the time between Save and the atomic file commit.
int timeHtml(const QString& input,const QFileInfo& destination)
{
    const auto output=destination.absoluteDir();
    const auto path=destination.absoluteFilePath();
    require(QDir().mkpath(output.absolutePath()) && !QFileInfo::exists(path),"choose an empty HTML output path");
    Stp::DocumentWorkspace workspace;
    workspace.resize(1280,800);
    workspace.show();
    QElapsedTimer clock;
    clock.start();
    workspace.openFiles({input});
    auto action=workspace.findChild<QAction*>("workspaceExportModelHtml");
    while (action && !action->isEnabled() && clock.elapsed()<900000) QTest::qWait(25);
    require(action && action->isEnabled(),"model import failed");
    auto* window=workspace.currentDocument();
    auto* bar=window->findChild<QProgressBar*>("taskProgress");
    auto* cancel=window->findChild<QPushButton*>("cancelTask");
    require(bar && cancel,"export controls missing");
    std::cout<<"model_ready_ms "<<clock.elapsed()<<std::endl;
    int high=-1;
    bool interactive=false, monotonic=true;
    QObject::connect(bar,&QProgressBar::valueChanged,window,[&](int percent) {
        if (percent<0 || !bar->maximum()) return;
        monotonic &= percent>=high;
        high=percent;
        if (!interactive && percent>=5 && percent<95 && bar->isVisible() && cancel->isVisible() && cancel->isEnabled())
            interactive=workspace.grab().save(output.filePath("HTML导出进度.png"));
    });
    bool started=false;
    QString failure;
    QTimer timer;
    QObject::connect(&timer,&QTimer::timeout,[&] {
        auto* dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!dialog) return;
        if (auto* box=qobject_cast<QMessageBox*>(dialog)) {
            failure=box->text();
            box->reject();
        } else if (auto* picker=qobject_cast<QFileDialog*>(dialog)) {
            picker->setDirectory(output.absolutePath());
            picker->selectFile(path);
            if (auto* editor=picker->findChild<QLineEdit*>("fileNameEdit"))
                editor->setText(destination.fileName());
            started=true;
            clock.restart();
            dialog->accept();
        } else if (dialog->findChild<QComboBox*>("modelExportScope")) {
            dialog->accept();
        }
    });
    timer.start(25);
    action->trigger();
    while (failure.isEmpty() && window->isBusy() && clock.elapsed()<900000) QTest::qWait(10);
    timer.stop();
    std::cout<<"export_ms "<<clock.elapsed()<<" bytes "<<QFileInfo(path).size()<<" visible "<<interactive
             <<" monotonic "<<monotonic<<" last "<<high<<std::endl;
    if (!failure.isEmpty()) throw std::runtime_error(failure.toStdString());
    require(started && !window->isBusy() && QFileInfo(path).size()>0 && interactive && monotonic && high==100,
            "desktop HTML export or progress failed");
    return 0;
}

}

int main(int argc, char** argv)
{
    if (argc == 4 && QByteArray(argv[1])=="--stp-drawing-worker") {
        QCoreApplication worker(argc,argv);
        return Stp::drawingWorkerMain(worker.arguments().at(2), worker.arguments().at(3).toUInt());
    }
    Mayo::QtOpenGlUtils::platformSetup(argc,argv);
#ifdef Q_OS_MACOS
    auto format = QSurfaceFormat::defaultFormat();
    format.setVersion(4,1);
    format.setProfile(QSurfaceFormat::CoreProfile);
    QSurfaceFormat::setDefaultFormat(format);
#endif
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc,argv);
    app.setStyle(QStyleFactory::create("Fusion"));
    auto palette = app.palette();
    for (auto role : {QPalette::WindowText,QPalette::Text,QPalette::ButtonText,QPalette::ToolTipText})
        palette.setColor(role,QColor("#233a56"));
    palette.setColor(QPalette::Window,QColor("#eef2f7"));
    palette.setColor(QPalette::Base,Qt::white);
    palette.setColor(QPalette::AlternateBase,QColor("#f6f8fb"));
    palette.setColor(QPalette::Button,QColor("#f0f4f9"));
    palette.setColor(QPalette::Highlight,QColor("#2f6cb0"));
    palette.setColor(QPalette::HighlightedText,Qt::white);
    palette.setColor(QPalette::PlaceholderText,QColor("#60758b"));
    palette.setColor(QPalette::Disabled,QPalette::ButtonText,QColor("#8997a7"));
    app.setPalette(palette);
    qputenv("CSF_ShadersDirectory", QByteArray(STP_OCCT_RESOURCE_DIR)+"/Shaders");
    try {
        if (argc==5 && app.arguments().at(1)=="--time-drawing")
            return timeDrawing(app.arguments().at(2), QDir(app.arguments().at(3)), app.arguments().at(4).toInt());
        if (argc==4 && app.arguments().at(1)=="--time-html")
            return timeHtml(app.arguments().at(2), QFileInfo(app.arguments().at(3)));
        const QDir repo(argc>1 ? QString::fromLocal8Bit(argv[1]) : QDir::currentPath());
        QTemporaryDir output;
        require(output.isValid(),"temporary export folder is unavailable");
        Stp::DocumentWorkspace workspace;
        workspace.resize(1200,740);
        workspace.show();
        const auto cubePath = repo.absoluteFilePath("tests/inputs/cube.step");
        const auto assemblyPath = repo.absoluteFilePath("samples/colored-assembly.step");
        workspace.openFiles({cubePath,assemblyPath});
        auto tabs = workspace.findChild<QTabWidget*>("documentTabs");
        require(tabs && tabs->count()==2, "two model tabs are required");
        tabs->setCurrentIndex(0);
        auto cube = workspace.currentDocument();
        waitFor([&]{return cube && cube->document() && !cube->isBusy();}, "first STEP did not finish loading");
        const auto pdf = output.filePath("part.pdf");
        exportFromMenu(workspace.findChild<QAction*>("workspaceGenerateDrawing"),cube,pdf,true,1);
        require(read(pdf).startsWith("%PDF"),"drawing preview failed to save PDF");

        tabs->setCurrentIndex(1);
        auto assembly = workspace.currentDocument();
        waitFor([&]{return assembly && assembly!=cube && assembly->document() && !assembly->isBusy();},
                "second STEP did not finish loading");
        auto toolbar = assembly->findChild<QToolBar*>("mainToolbar");
        auto display = toolbar->findChild<QToolButton*>("displayCommands");
        auto edit = toolbar->findChild<QToolButton*>("editCommands");
        auto exports = toolbar->findChild<QToolButton*>("exportCommands");
        auto more = toolbar->findChild<QToolButton*>("moreCommands");
        require(display && edit && exports && more, "toolbar group missing");
        const auto evidence = qEnvironmentVariable("STP_UI_EVIDENCE_DIR");
        const auto capture = [&](const QString& file) {
            if (!evidence.isEmpty()) {
                require(QDir().mkpath(evidence),"cannot create evidence directory");
                require(workspace.grab().save(QDir(evidence).filePath(file)),"toolbar screenshot failed");
            }
        };
        require(display->isVisible() && edit->isVisible() && exports->isVisible() && !more->isVisible(),
                "normal width did not show command groups");
        require(toolbar->actions().contains(workspace.findChild<QAction*>("workspaceOpen")),
                "embedded toolbar did not reuse global Open action");
        auto views = toolbar->findChild<QMenu*>("standardView");
        require(views && views->actions().size()==10, "standard views or projection modes missing");
        views->actions().last()->trigger();
        require(assembly->findChild<Stp::ViewerWidget*>()->view()->Camera()->ProjectionType()
                ==Graphic3d_Camera::Projection_Perspective, "perspective menu failed");
        views->actions().at(1)->trigger();
        require(views->actions().at(1)->isChecked() && views->actions().at(8)->isChecked(),
                "standard view and projection checks did not update together");
        views->actions().first()->trigger();
        QTest::qWait(60);
        capture("workspace-standard.png");
        workspace.resize(900,660);
        QTest::qWait(100);
        require(more->isVisible() && !edit->isVisible() && !display->isVisible() && exports->isVisible()
                && more->menu()->actions().contains(edit->menu()->menuAction())
                && more->menu()->actions().contains(display->menu()->menuAction()),
                "narrow toolbar lost command groups");
        capture("workspace-compact.png");
        workspace.resize(1200,740);
        QTest::qWait(100);
        require(!more->isVisible() && display->isVisible() && edit->isVisible(), "toolbar did not expand again");
        auto tree = assembly->findChild<QTreeWidget*>("assemblyTree");
        require(tree, "assembly tree missing");
        QTreeWidgetItem* branch = nullptr;
        for (QTreeWidgetItemIterator it(tree); *it; ++it)
            if ((*it)->parent() && (*it)->childCount()>1) { branch=*it; break; }
        require(branch, "nested assembly fixture missing");
        tree->clearSelection();
        tree->setCurrentItem(branch);
        const auto html = output.filePath("subset.html");
        exportFromMenu(workspace.findChild<QAction*>("workspaceExportModelHtml"),assembly,html,false,2);
        const auto bytes = read(html);
        const QByteArray marker = "id=\"model\">";
        const auto begin = bytes.indexOf(marker);
        const auto end = bytes.indexOf("</script>",begin);
        require(begin>=0 && end>begin, "exported HTML does not embed its model");
        const auto doc = QJsonDocument::fromJson(bytes.sliced(begin+marker.size(),end-begin-marker.size())).object();
        require(doc["format"]==2 && bytes.count(marker)==1 &&
                doc["meshes"].toArray().first().toObject()["attributes"].isObject(),"missing compressed model");
        require(doc["title"].toString()==QFileInfo(assemblyPath).completeBaseName(),"HTML exported the inactive tab");
        std::set<int> expected;
        const auto& occurrences = assembly->document()->occurrences;
        std::vector<int> pending{branch->data(0,Qt::UserRole).toInt()};
        while (!pending.empty()) {
            const int id = pending.back();
            pending.pop_back();
            const auto& node = occurrences.at(id);
            if (node.partIndex>=0) expected.insert(id);
            pending.insert(pending.end(),node.children.begin(),node.children.end());
        }
        std::set<int> actual;
        for (const auto& value : doc["nodes"].toArray()) {
            const auto node = value.toObject();
            if (node.contains("mesh")) actual.insert(node["id"].toInt());
        }
        require(expected.size()>1 && expected==actual,"HTML contains the wrong subassembly instances");
        const auto htmlAction = workspace.findChild<QAction*>("workspaceExportModelHtml");
        const auto withDrawing = output.filePath("whole.html");
        exportFromMenu(htmlAction,assembly,withDrawing,false,0,true);
        const auto fullBytes = read(withDrawing);
        const auto pos = fullBytes.indexOf(marker)+marker.size();
        const auto whole = QJsonDocument::fromJson(fullBytes.sliced(pos,fullBytes.indexOf("</script>",pos)-pos)).object();
        const auto files = whole["attachments"].toObject();
        const auto fileData = [&](const char* extension) {
            const auto file=files[extension].toObject();
            QByteArray result;
            for (const QJsonValue block:file["blocks"].toArray()) {
                auto bytes=QByteArray::fromBase64(block["data"].toString().toLatin1());
                const auto size=block["size"].toInt();
                if (block["codec"]=="deflate") {
                    const auto prefix=qToBigEndian(quint32(size));
                    bytes.prepend(reinterpret_cast<const char*>(&prefix),sizeof(prefix));
                    bytes=qUncompress(bytes);
                }
                require(bytes.size()==size,"corrupt drawing block");
                result+=bytes;
            }
            require(result.size()==file["size"].toInteger(),"attachment not restored");
            return result;
        };
        require(fileData("pdf").startsWith("%PDF") && fileData("dxf").contains("ENTITIES"),
                "formal drawing attachments are missing or incomplete");
        require(doc["attachments"].toObject().isEmpty(),"plain HTML contains unexpected attachments");
        branch->setCheckState(0,Qt::Unchecked);
        const auto visiblePath = output.filePath("visible.html");
        exportFromMenu(htmlAction,assembly,visiblePath,false,1);
        const auto visibleBytes = read(visiblePath);
        const auto start = visibleBytes.indexOf(marker)+marker.size();
        const auto visible = QJsonDocument::fromJson(visibleBytes.sliced(start,visibleBytes.indexOf("</script>",start)-start)).object();
        std::set<int> visibleIds;
        for (const auto& value : visible["nodes"].toArray()) {
            const auto node = value.toObject();
            if (node.contains("mesh")) visibleIds.insert(node["id"].toInt());
        }
        const auto displayed=assembly->findChild<Stp::ViewerWidget*>()->displayedLeafOccurrences();
        require(!visibleIds.empty() && visibleIds==std::set<int>(displayed.begin(),displayed.end()),
                "visible scope did not follow tree check state");
        for (int id : expected) require(!visibleIds.count(id),"excluded instance leaked into visible export");
        if (!evidence.isEmpty()) {
            for (const auto& path : {html,withDrawing,visiblePath})
                require(QFile::copy(path,QDir(evidence).filePath(QFileInfo(path).fileName())),"copy HTML evidence");
        }
        std::cout<<"WORKSPACE EXPORT PASS: visible cube to PDF preview, selected subassembly to self-contained HTML, active-tab routing and scope defaults\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr<<error.what()<<std::endl;
        return 1;
    }
}
