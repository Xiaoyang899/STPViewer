#include "main_window.h"
#include "part_transform_panel.h"
#include "section_panel.h"
#include <QUndoCommand>
#include "assembly_export.h"
#include "drawing.h"
#include "drawing_geometry.h"
#include "export_scene.h"
#include "html_export.h"
#include <QDialogButtonBox>
#include <QStandardItemModel>
#include "fullscreen_button.h"
#include <QRandomGenerator>
#include <QColorDialog>
#include <QSettings>
#if defined(Q_OS_MACOS)
#include "mac_accessibility.h"
#endif
#include "measurement_panel.h"
#include "author_signature.h"
#include "viewer_widget.h"
#include "bom_export.h"
#include "part_export.h"
#include <QApplication>
#include <QAction>
#include <QActionGroup>
#include <QCheckBox>
#include <QButtonGroup>
#include <QGridLayout>
#include <QCloseEvent>
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QDialog>
#include <QDockWidget>
#include <QDragEnterEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHeaderView>
#include <QIcon>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMenuBar>
#include <QMessageBox>
#include <QMouseEvent>
#include <QOpenGLWidget>
#include <QMimeData>
#include "task_progress.h"
#include <QPushButton>
#include <QSaveFile>
#include <QScreen>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSlider>
#include <QStatusBar>
#include <QStyle>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTabWidget>
#include "cad_job_queue.h"
#include <QDesktopServices>
#include <QUrl>
#include <QTabBar>
#include <QStackedWidget>
#include <QStyledItemDelegate>
#include <QShortcut>
#include <QPointer>
#include <QShowEvent>
#include <QToolButton>
#include <QMenu>
#include <QTextEdit>
#include <QThread>
#include <QTimer>
#include <QToolBar>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <Standard_Failure.hxx>
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRep_Tool.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#endif
#include <algorithm>
#include <exception>
#include <cmath>

namespace Stp {
namespace {
class CommandToolBar final : public QToolBar {
public:
    explicit CommandToolBar(QWidget* parent) : QToolBar(QStringLiteral("主工具栏"), parent) {}

    void addGroup(QMenu* menu, const char* name, int collapseAt = 0)
    {
        auto button = new QToolButton(this);
        button->setObjectName(QString::fromLatin1(name));
        button->setText(menu->title());
        button->setMenu(menu);
        button->setPopupMode(QToolButton::InstantPopup);
        button->setToolButtonStyle(Qt::ToolButtonTextOnly);
        auto action = addWidget(button);
        if (collapseAt) m_groups.push_back({menu, action, collapseAt});
    }

    void finishGroups()
    {
        m_more = new QMenu(QStringLiteral("更多"), this);
        addGroup(m_more, "moreCommands");
        m_moreButton = actions().last();
        updateGroups();
    }

protected:
    void resizeEvent(QResizeEvent* event) override
    {
        updateGroups();
        QToolBar::resizeEvent(event);
    }

private:
    void updateGroups()
    {
        if (!m_moreButton) return;
        // Share the same menus, including their document-bound checked and enabled states.
        for (const auto& group : m_groups) {
            const bool tucked = width() <= group.collapseAt;
            group.button->setVisible(!tucked);
            if (tucked) {
                if (!m_more->actions().contains(group.menu->menuAction()))
                    m_more->addMenu(group.menu);
            } else {
                m_more->removeAction(group.menu->menuAction());
            }
        }
        m_moreButton->setVisible(!m_more->isEmpty());
    }

    struct Group { QMenu* menu; QAction* button; int collapseAt; };
    std::vector<Group> m_groups;
    QMenu* m_more = nullptr;
    QAction* m_moreButton = nullptr;
};

class ColorCommand final:public QUndoCommand {
public:
    ColorCommand(Stp::ColorEdits before,Stp::ColorEdits after,QString text,
                 std::function<void(const Stp::ColorEdits&)> apply)
        :QUndoCommand(text),m_before(std::move(before)),m_after(std::move(after)),m_apply(std::move(apply)){}
    void undo() override {m_apply(m_before);}
    void redo() override {m_apply(m_after);}
private:
    Stp::ColorEdits m_before,m_after;std::function<void(const Stp::ColorEdits&)> m_apply;
};

QString number(double value) { return QString::number(value, 'g', 10); }
QString optionalNumber(const std::optional<double>& value) { return value ? number(*value) : QStringLiteral("未提供/不可计算"); }
QTableWidget* table(const QStringList& headers)
{
    auto widget=new QTableWidget(0,headers.size());
    widget->setHorizontalHeaderLabels(headers);
    widget->setEditTriggers(QAbstractItemView::NoEditTriggers);
    widget->setSelectionBehavior(QAbstractItemView::SelectRows);
    widget->setAlternatingRowColors(true);
    widget->verticalHeader()->hide();
    widget->horizontalHeader()->setStretchLastSection(true);
    widget->verticalHeader()->setDefaultSectionSize(29);
    return widget;
}
void cell(QTableWidget* table,int row,int col,const QString& text)
{
    auto item=new QTableWidgetItem(text); item->setToolTip(text);
    item->setFlags(item->flags()&~Qt::ItemIsEditable);
    table->setItem(row,col,item);
}
constexpr int FieldRole=Qt::UserRole+1;
constexpr int EditorValueRole=Qt::UserRole+2;
class MissingFieldDelegate final : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void setEditorData(QWidget* editor,const QModelIndex& index) const override {
        if(auto line=qobject_cast<QLineEdit*>(editor)) {
            line->setText(index.data(EditorValueRole).toString());line->selectAll();
        }else QStyledItemDelegate::setEditorData(editor,index);
    }
    void setModelData(QWidget* editor,QAbstractItemModel* model,const QModelIndex& index) const override {
        auto line=qobject_cast<QLineEdit*>(editor);
        if(line)model->setData(index,line->text(),Qt::EditRole);
        else QStyledItemDelegate::setModelData(editor,model,index);
    }
};
void editableField(QTableWidgetItem* item,int partIndex,int field,const QString& value,bool editable,const QString& source)
{
    item->setData(Qt::UserRole,partIndex);item->setData(FieldRole,field);item->setData(EditorValueRole,value);
    if(editable)item->setFlags(item->flags()|Qt::ItemIsEditable);
    item->setToolTip(editable?QStringLiteral("%1；双击填写或修改，清空可撤回。密度单位 kg/m³，必须为有限正数。仅用于本次文件会话和 Excel 计算，同一零件定义的实例共享该值。").arg(source):QStringLiteral("%1；文件提供的属性保留原值。").arg(source));
}
void enableManualEditing(QTableWidget* widget)
{
    widget->setEditTriggers(QAbstractItemView::DoubleClicked|QAbstractItemView::EditKeyPressed);
    widget->setItemDelegate(new MissingFieldDelegate(widget));
    auto editShortcut=new QShortcut(QKeySequence(Qt::Key_F2),widget);
    editShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    QObject::connect(editShortcut,&QShortcut::activated,widget,[widget]{
        if(auto item=widget->currentItem();item&&(item->flags()&Qt::ItemIsEditable))widget->editItem(item);
    });
}
QSlider* slider(int value=0)
{
    auto item=new QSlider(Qt::Horizontal); item->setRange(0,100); item->setValue(value); item->setMinimumWidth(95); return item;
}
bool isStep(const QString& path)
{
    const auto suffix=QFileInfo(path).suffix().toLower(); return suffix=="stp" || suffix=="step";
}
} // namespace

MainWindow::MainWindow(QWidget* parent
                       , CadJobQueue* jobs, quint64 owner
                       ) : QMainWindow(parent)
{
#if defined(Q_OS_MACOS)
    installMacAccessibilityCompatibility();
#endif
    m_jobs=jobs;m_owner=owner;m_embedded=jobs!=nullptr;
    if(m_embedded){
        setWindowFlags(Qt::Widget);
        auto localMenu=new QMenuBar(nullptr);localMenu->setNativeMenuBar(false);setMenuBar(localMenu);
    }
    setObjectName("mainWindow"); setWindowTitle(QStringLiteral("STP Viewer · 离线工程查看器[*]"));
    const QRect available=screen()?screen()->availableGeometry():QRect(0,0,1440,920);
    // QScreen reports logical pixels; do not multiply by the display's DPI scale.
    m_compactLayout=available.width()<1280||available.height()<800;
    setAcceptDrops(true);
    buildUi();
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    if(!m_embedded)setMinimumSize(900,640);
#endif
    if(m_embedded){
        menuBar()->setNativeMenuBar(false);menuBar()->hide();
        m_openAction->setVisible(false);m_openAction->setShortcut({});
        for(auto dock:findChildren<QDockWidget*>()){
            dock->setFeatures(QDockWidget::DockWidgetClosable|QDockWidget::DockWidgetMovable);
            dock->setMinimumWidth(dock->objectName()==QStringLiteral("detailsDock")?(m_measurementPanel?340:255):180);
        }
        for(auto action:findChildren<QAction*>())if(!action->shortcut().isEmpty()){
            action->setShortcutContext(Qt::WidgetWithChildrenShortcut);addAction(action);
        }
        m_view->setJobQueue(m_jobs,m_owner);
        connect(m_jobs,&CadJobQueue::ownerDrained,this,[this](quint64 owner){if(owner==m_owner)finishSessionClose();});
        connect(m_view,&ViewerWidget::shutdownReady,this,&MainWindow::finishSessionClose);
        return;
    }
    const QSize initial(std::min(1440,std::max(320,available.width()-32)),
                        std::min(920,std::max(240,available.height()-64)));
    resize(initial);
    move(available.center()-QPoint(width()/2,height()/2));
}

MainWindow::~MainWindow()
{
    if(m_cancelFlag) m_cancelFlag->store(true);
    if(m_worker) m_worker->wait();
}

bool MainWindow::cancelViewportPick()
{
    if(m_view->sectionPicking()){m_view->cancelSectionPlanePick();return true;}
    if(m_view->faceColorPicking()){m_view->setFaceColorPicking(false);return true;}
    if(m_view->measurementPicking()){
        if(m_measurementPanel)m_measurementPanel->cancelForSessionSwitch();
        return true;
    }
    return false;
}

void MainWindow::setViewportOnly(bool active)
{
    if(active==m_viewportOnly)return;
    auto page=findChild<QWidget*>("modelPage");auto layout=page?page->layout():nullptr;
    if(!layout)return;
    m_view->finishPartDrag();
    if(active){
        dismissAppearanceMenu();
        m_viewportDockState=saveState();m_viewportFocus=QApplication::focusWidget();
        m_viewportMargins=layout->contentsMargins();m_viewportSpacing=layout->spacing();
        m_viewportVisibility.clear();
        const auto hide=[this](QWidget* widget){if(!widget)return;
            const auto found=std::find_if(m_viewportVisibility.begin(),m_viewportVisibility.end(),[widget](const auto& p){return p.first==widget;});
            if(found==m_viewportVisibility.end()){m_viewportVisibility.push_back({widget,!widget->isHidden()});widget->hide();}};
        for(int i=0;i<layout->count();++i)if(auto widget=layout->itemAt(i)->widget();widget&&widget!=m_view)hide(widget);
        for(auto dock:findChildren<QDockWidget*>())hide(dock);
        for(auto toolbar:findChildren<QToolBar*>())hide(toolbar);
        hide(menuBar());hide(statusBar());
        layout->setContentsMargins(0,0,0,0);layout->setSpacing(0);
        m_viewportOnly=true;
    }else{
        m_viewportOnly=false;layout->setContentsMargins(m_viewportMargins);layout->setSpacing(m_viewportSpacing);
        for(const auto& entry:m_viewportVisibility)if(entry.first)entry.first->setVisible(entry.second);
        restoreState(m_viewportDockState);m_viewportVisibility.clear();
        if(m_viewportFocus)m_viewportFocus->setFocus();
    }
    if(m_fullscreenButton)m_fullscreenButton->setFullscreen(active);
    m_view->update();
}

void MainWindow::buildUi()
{
    auto toolbar = new CommandToolBar(this);
    addToolBar(toolbar);
    toolbar->setObjectName("mainToolbar");
    toolbar->setMovable(false); toolbar->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_openAction=toolbar->addAction(style()->standardIcon(QStyle::SP_DialogOpenButton),QStringLiteral("打开"),this,&MainWindow::chooseFile);
    m_openAction->setShortcut(QKeySequence::Open); m_openAction->setObjectName("openStep");
    auto fit=toolbar->addAction(QStringLiteral("适配窗口"),[this]{m_view->fitAll();}); fit->setShortcut(Qt::Key_F);
    fit->setObjectName("fitAll");
    auto views = new QMenu(QStringLiteral("标准视图"), toolbar);
    views->setObjectName("standardView");
    auto fitButton = qobject_cast<QToolButton*>(toolbar->widgetForAction(fit));
    fitButton->setMenu(views);
    fitButton->setPopupMode(QToolButton::MenuButtonPopup);
    auto orientations = new QActionGroup(views);
    const QStringList names = {QStringLiteral("等轴测"),QStringLiteral("前视"),QStringLiteral("后视"),
        QStringLiteral("左视"),QStringLiteral("右视"),QStringLiteral("俯视"),QStringLiteral("仰视")};
    for (int i=0; i<names.size(); ++i) {
        auto action = views->addAction(names[i],this,[this,i]{ m_view->alignStandardView(i); });
        action->setCheckable(true);
        orientations->addAction(action);
    }
    orientations->actions().first()->setChecked(true);
    views->addSeparator();
    auto projection = new QActionGroup(views);
    auto ortho = views->addAction(QStringLiteral("正交"),this,[this]{m_view->setPerspective(false);});
    auto perspective = views->addAction(QStringLiteral("透视"),this,[this]{m_view->setPerspective(true);});
    for (auto action : {ortho,perspective}) { action->setCheckable(true); projection->addAction(action); }
    ortho->setChecked(true);
    auto display = new QMenu(QStringLiteral("显示"), toolbar);
    auto edit = new QMenu(QStringLiteral("编辑"), toolbar);
    auto exports = new QMenu(QStringLiteral("图纸与导出"), toolbar);
    toolbar->addGroup(display, "displayCommands", 1000);
    toolbar->addGroup(edit, "editCommands", 1000);
    m_showAllAction=display->addAction(QStringLiteral("显示全部"),this,&MainWindow::showAllOccurrences);
    m_showAllAction->setObjectName("showAllOccurrences");
    m_showAllAction->setEnabled(false);
    m_undoAppearanceAction=new QAction(QStringLiteral("还原一步"),this);m_undoAppearanceAction->setObjectName("undoAppearance");
    m_resetAppearanceAction=new QAction(QStringLiteral("全部复原"),this);m_resetAppearanceAction->setObjectName("resetAllAppearance");
    m_undoAppearanceAction->setEnabled(false);m_resetAppearanceAction->setEnabled(false);
    m_undoAppearanceAction->setToolTip(QStringLiteral("还原当前文件最近一次临时透明或隐藏操作；保留勾选、选择、相机与模型状态。"));
    m_resetAppearanceAction->setToolTip(QStringLiteral("清除当前文件的临时透明、临时隐藏和外观还原历史；保留装配树勾选与原始模型。"));
    connect(m_undoAppearanceAction,&QAction::triggered,this,&MainWindow::undoAppearance);
    connect(m_resetAppearanceAction,&QAction::triggered,this,&MainWindow::resetAppearance);
    connect(m_undoAppearanceAction,&QAction::changed,this,&MainWindow::stateChanged);
    connect(m_resetAppearanceAction,&QAction::changed,this,&MainWindow::stateChanged);
    m_pmiAction=display->addAction(QStringLiteral("显示标注")); m_pmiAction->setCheckable(true); m_pmiAction->setChecked(true);
    m_pmiAction->setObjectName("togglePmi");
    connect(m_pmiAction,&QAction::toggled,this,[this](bool on){m_view->setAnnotationsVisible(on);});
    m_bomPageAction=exports->addAction(QStringLiteral("BOM 与导入诊断"));
    m_bomPageAction->setObjectName("showBomPage");m_bomPageAction->setCheckable(true);
    connect(m_bomPageAction,&QAction::toggled,this,&MainWindow::setBomPageVisible);
    m_bomAction=exports->addAction(QStringLiteral("导出 Excel BOM"),this,&MainWindow::saveBom);
    m_partsAction=exports->addAction(QStringLiteral("拆分导出 STEP"),this,&MainWindow::saveParts);
    m_bomAction->setObjectName("exportBom");m_partsAction->setObjectName("exportParts");
    m_bomAction->setToolTip(QStringLiteral("导出勾选实例的 BOM，包含人工补充属性与计算质量。"));
    m_partsAction->setToolTip(QStringLiteral("仅拆分勾选的零件定义；STEP 保留原始几何与文件属性，人工输入见 Excel。"));
    m_bomAction->setEnabled(false); m_partsAction->setEnabled(false);
    m_transformAction=edit->addAction(QStringLiteral("移动 / 旋转"),this,&MainWindow::openPlacementPanel);
    m_transformAction->setObjectName("editPlacement");m_transformAction->setEnabled(false);
    m_saveAssemblyAction=exports->addAction(QStringLiteral("另存 STEP…"),[this]{saveAssembly();});
    m_saveAssemblyAction->setObjectName("saveAssemblyStep");m_saveAssemblyAction->setEnabled(false);
    m_saveAssemblyAction->setToolTip(QStringLiteral("保存完整装配、已应用位置和零件颜色；剖切、封盖、抓手和爆炸仅影响显示。"));
    auto fileMenu=menuBar()->addMenu(QStringLiteral("文件")); fileMenu->addAction(m_openAction); fileMenu->addAction(m_bomAction); fileMenu->addAction(m_partsAction);
    fileMenu->addAction(m_saveAssemblyAction);
    m_drawingAction = exports->addAction(QStringLiteral("四视图图纸…"), this, [this]{ openModelExport(true); });
    m_htmlAction = exports->addAction(QStringLiteral("导出交互式 HTML…"), this, [this]{ openModelExport(false); });
    exports->insertAction(m_bomPageAction,m_drawingAction);
    exports->insertAction(m_bomPageAction,m_htmlAction);
    exports->insertSeparator(m_bomPageAction);
    exports->insertAction(m_partsAction,m_saveAssemblyAction);
    exports->insertSeparator(m_saveAssemblyAction);
    m_drawingAction->setObjectName("generateDrawing");
    m_htmlAction->setObjectName("exportModelHtml");
    for (auto action : {m_drawingAction, m_htmlAction}) {
        action->setEnabled(false);
        fileMenu->addAction(action);
    }
    fileMenu->addSeparator(); fileMenu->addAction(QStringLiteral("退出"),this,&QWidget::close);
    auto viewMenu=menuBar()->addMenu(QStringLiteral("视图")); viewMenu->setObjectName("viewMenu");
    viewMenu->addAction(m_undoAppearanceAction);viewMenu->addAction(m_resetAppearanceAction);viewMenu->addSeparator();
    viewMenu->addAction(m_transformAction);
    auto backgroundMenu=viewMenu->addMenu(QStringLiteral("背景颜色"));backgroundMenu->setObjectName("backgroundMenu");
    const QStringList bgNames={QStringLiteral("原有浅色渐变"),QStringLiteral("白色"),QStringLiteral("浅灰"),QStringLiteral("深灰"),QStringLiteral("自定义…")};
    const QStringList bgKeys={"gradient","white","gray","dark","custom"};
    for(int i=0;i<bgKeys.size();++i){
        auto action=backgroundMenu->addAction(bgNames[i]);action->setObjectName("background_"+bgKeys[i]);
        connect(action,&QAction::triggered,this,[this,key=bgKeys[i]]{
            QSettings settings;auto color=settings.value("view/customBackground",QColor("#c6d9eb")).value<QColor>();
            if(key=="custom"){color=QColorDialog::getColor(color,this,QStringLiteral("三维背景颜色"));if(!color.isValid())return;settings.setValue("view/customBackground",color);}
            settings.setValue("view/background",key);
            for(auto widget:QApplication::allWidgets()){
                if(auto viewer=qobject_cast<ViewerWidget*>(widget))viewer->reloadBackground();
                if(auto button=qobject_cast<ViewportFullscreenButton*>(widget))button->setDarkBackground(key=="dark"||(key=="custom"&&color.lightnessF()<.5));
            }
        });
    }
    auto helpMenu=menuBar()->addMenu(QStringLiteral("帮助"));helpMenu->setObjectName("helpMenu");
    helpMenu->addAction(QStringLiteral("操作说明"),[this]{QMessageBox::information(this,QStringLiteral("操作说明"),QString::fromUtf8(
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
        "抓手关闭：左键拖动旋转\n抓手开启：左键选中零件，按住拖动摆放，松开保留位置\n"
#else
        "左键拖动：旋转\n"
#endif
        "右键单击：隔离选中 / 显示全部 / 临时透明 / 隐藏 / 还原\n右键拖动：平移\n"
        "滚轮或触控板缩放：缩放\n双击 / F：适配窗口\n点击：选中零件；%2 点击：多选\n\n"
        "可连续打开或拖入多个 STEP，每个文件保留独立标签页。再次打开同一路径会切换到已有标签；标签关闭按钮、%1 或文件菜单可关闭当前或全部文件。关闭会直接丢弃当前会话的人工输入；关闭全部后仍可继续打开。\n\n"
        "在“图纸与导出”中选择“BOM 与导入诊断”打开独立页面，点击“返回三维”继续查看模型。装配树勾选框决定 BOM 数量和 Excel/STEP 导出范围；鼠标高亮用于查看属性。缺失材料和密度可双击填写，人工输入仅保留在本次文件会话，进入 Excel 并参与质量计算，原 STEP 属性保持不变。右侧列出三维操作提示。\n\n"
        "在三维区或装配树右击选中的对象，选择“隔离选中”可单独查看整组选中实例，并同步树勾选和 BOM。“显示全部”恢复全部实例并适配窗口。右键“隐藏零件”和“透明显示（70%）”只改临时外观，可用“还原一步”恢复。\n\n"
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
        "装配爆炸区的手掌图标为“抓手”开关：展开手掌为关闭，蓝底抓握手掌为开启。开启后，每次拖动只移动鼠标命中的一个零件实例，沿当前屏幕平面摆放，不旋转零件。再次拖动可继续调整，空白处拖动不改变位置。关闭抓手恢复左键旋转，摆放位置保留。右键平移与滚轮缩放仍可使用。\n\n"
        "装配爆炸区“复位”将所有零件恢复到导入位置并把爆炸归零，保留相机、选择与抓手开关。外观“全部复原”不改变摆放位置。抓手与爆炸叠加，剖切继续使用原始范围。每个标签页独立保留抓手和摆放状态，关闭后重新打开恢复初始状态。摆放只影响显示，工程属性、BOM 与 STEP 导出仍使用原始位置。\n\n"
#endif
        "装配树勾选框控制显隐。爆炸、抓手和剖切只影响显示。位置编辑应用后可另存 STEP；拆分导出仍使用原始定义。\n\nBOM 为 STEP 几何/装配清单，缺失材料与密度不会自动推断。PMI 的支持状态请查看标注及诊断面板。").arg(QKeySequence(Qt::CTRL|Qt::Key_W).toString(QKeySequence::NativeText),QKeySequence(Qt::CTRL).toString(QKeySequence::NativeText).replace("+", "")));});
    helpMenu->addAction(QStringLiteral("关于与开源许可"),[this]{QMessageBox::about(this,QStringLiteral("STP Viewer 1.2.00"),QStringLiteral(
        "完全离线的 STEP 工程查看器\n\n基于 Mayo v0.10.0（BSD-2-Clause）\nQt 6.8.3 · Open CASCADE 7.9.3\nlibxlsxwriter 1.2.4\n\n依赖及许可文本随发行包提供。标注支持范围和验证状态见随包说明。"));});

    auto center=new QWidget; auto centerLayout=new QVBoxLayout(center); centerLayout->setContentsMargins(8,4,8,4); centerLayout->setSpacing(6);
    m_importFailure=new QWidget;m_importFailure->setObjectName("importFailure");
    auto failureLayout=new QHBoxLayout(m_importFailure);failureLayout->setContentsMargins(4,4,4,4);
    m_importError=new QLabel;m_importError->setObjectName("importError");m_importError->setWordWrap(true);
    auto retry=new QPushButton(QStringLiteral("重试读取"));retry->setObjectName("retryImport");
    failureLayout->addWidget(m_importError,1);failureLayout->addWidget(retry);
    connect(retry,&QPushButton::clicked,this,[this]{beginLoadDocument(m_sessionPath);});
    centerLayout->addWidget(m_importFailure);m_importFailure->hide();
    m_summary=new QLabel(QStringLiteral("打开或拖入 STEP 文件，查看装配结构、几何信息和标注")); m_summary->setObjectName("documentSummary");
    m_summary->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);m_summary->setVisible(!m_compactLayout);
    centerLayout->addWidget(m_summary);
    m_view=new ViewerWidget(this); centerLayout->addWidget(m_view,1);
    connect(m_view, &ViewerWidget::standardViewChanged, orientations, [orientations](int index){
        if (index >= 0) orientations->actions().at(index)->setChecked(true);
        else if (auto action = orientations->checkedAction()) action->setChecked(false);
    });
    connect(m_view, &ViewerWidget::perspectiveChanged, projection, [ortho,perspective](bool enabled){
        (enabled ? perspective : ortho)->setChecked(true);
    });
    m_fullscreenButton=new ViewportFullscreenButton(m_view->findChild<QOpenGLWidget*>("cadViewport"));
    connect(m_fullscreenButton,&ViewportFullscreenButton::toggleRequested,this,[this]{
        if(m_embedded)emit viewportFullscreenRequested();
        else {const bool entering=!m_viewportOnly;setViewportOnly(entering);if(entering)showFullScreen();else showNormal();}
    });
    {QSettings settings;const auto key=settings.value("view/background","light").toString();
     m_fullscreenButton->setDarkBackground(key=="dark"||(key=="custom"&&settings.value("view/customBackground",QColor("#c6d9eb")).value<QColor>().lightnessF()<.5));}
    connect(m_view,&ViewerWidget::partContextMenuRequested,this,&MainWindow::showPartAppearanceMenu);
    const int availableHeight=screen()?screen()->availableGeometry().height():920;
    m_view->setMinimumSize(180,std::clamp(availableHeight/4,90,180));
    auto hint=new QLabel(QStringLiteral("左键旋转\n右键单击：零件菜单\n右键拖拽平移\n滚轮缩放\n双击适配\n还原一步 / 全部复原：临时透明与隐藏"));
    hint->setObjectName("interactionHint");hint->setWordWrap(true);
    hint->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Preferred);
    m_controls=new QWidget;
    auto explosionGroup=new QGroupBox(QStringLiteral("装配爆炸")); auto explosionLayout=new QVBoxLayout(explosionGroup);
    m_scope=new QComboBox; m_scope->setObjectName("explosionScope"); m_scope->addItem(QStringLiteral("总装"),-1);
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    m_partGrabHint=hint;
    m_partGrabAction=new QAction(QStringLiteral("抓手"),this);m_partGrabAction->setObjectName("togglePartGrab");
    m_partGrabAction->setCheckable(true);m_partGrabAction->setEnabled(false);
    QIcon grabIcon;
    grabIcon.addFile(QStringLiteral(":/stp/grab/open.svg"),QSize(),QIcon::Normal,QIcon::Off);
    grabIcon.addFile(QStringLiteral(":/stp/grab/closed.svg"),QSize(),QIcon::Normal,QIcon::On);
    m_partGrabAction->setIcon(grabIcon);
    m_fullscreenButton->setGrabAction(m_partGrabAction);
    m_partGrabAction->setToolTip(QStringLiteral("抓手：展开手掌为关闭，抓握手掌为开启。开启后左键拖动单个零件，松开保留位置；再次点击恢复左键旋转。"));
    auto grabButton=new QToolButton;grabButton->setObjectName("partGrabButton");
    grabButton->setToolButtonStyle(Qt::ToolButtonIconOnly);grabButton->setDefaultAction(m_partGrabAction);
    grabButton->setIconSize(QSize(28,28));grabButton->setAccessibleName(QStringLiteral("抓手"));
    auto scopeRow=new QHBoxLayout;scopeRow->addWidget(m_scope,1);scopeRow->addWidget(grabButton);explosionLayout->addLayout(scopeRow);
    viewMenu->addAction(m_partGrabAction);viewMenu->addSeparator();
    edit->addAction(m_partGrabAction);
    connect(m_view,&ViewerWidget::grabModeChanged,this,[this](bool active){
        {QSignalBlocker block(m_partGrabAction);m_partGrabAction->setChecked(active);}
        updatePartGrabState();emit stateChanged();
    });
    connect(m_partGrabAction,&QAction::toggled,this,[this](bool enabled){
        if(enabled&&m_measurementAction)m_measurementAction->setChecked(false);
        m_view->setGrabMode(enabled);updatePartGrabState();emit stateChanged();
    });
#else
    explosionLayout->addWidget(m_scope);
#endif
    auto explodeRow=new QHBoxLayout; m_explode=slider(); m_explode->setObjectName("explosionSlider"); auto explodeValue=new QLabel("0%");
    auto reset=new QPushButton(QStringLiteral("复位")); explodeRow->addWidget(m_explode,1); explodeRow->addWidget(explodeValue); explodeRow->addWidget(reset); explosionLayout->addLayout(explodeRow);
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    m_resetPartPositionsButton=reset;reset->setObjectName("resetPartPositions");
    reset->setToolTip(QStringLiteral("还原全部零件的摆放位置并将爆炸归零，保留相机、选择和抓手开关。"));
    connect(reset,&QPushButton::clicked,this,[this,explodeValue]{
        m_view->finishPartDrag();
        // Explicitly reset even when the slider is already at zero.
        QSignalBlocker block(m_explode);m_explode->setValue(0);
        explodeValue->setText(QStringLiteral("0%"));
        m_view->resetPartPositions();
        m_view->setExplosion(0,m_scope->currentData().toInt());
    });
#else
    connect(reset,&QPushButton::clicked,m_explode,[this]{m_explode->setValue(0);});
#endif
    connect(m_explode,&QSlider::valueChanged,this,[this,explodeValue](int value){explodeValue->setText(QString::number(value)+"%");m_view->setExplosion(value,m_scope->currentData().toInt());});
    connect(m_explode,&QSlider::sliderReleased,m_view,&ViewerWidget::fitAll);
    connect(m_scope,&QComboBox::currentIndexChanged,this,[this]{m_view->setExplosion(m_explode->value(),m_scope->currentData().toInt());});

    auto displayGroup=new QGroupBox(QStringLiteral("显示与透明度")); auto displayLayout=new QVBoxLayout(displayGroup);
    auto displayModes=new QComboBox; displayModes->addItems({QStringLiteral("着色 + 边线"),QStringLiteral("着色"),QStringLiteral("线框")});
    auto displayRow=new QHBoxLayout; displayRow->addWidget(displayModes,1);
    m_meshQuality=new QComboBox; m_meshQuality->setObjectName("meshQuality");
    m_meshQuality->addItems({QStringLiteral("精度：快速"),QStringLiteral("精度：标准"),QStringLiteral("精度：精细")});
    m_meshQuality->setCurrentIndex(1);
    m_meshQuality->setToolTip(QStringLiteral("重新生成显示三角网。精细档耗时与内存较多；精确几何、BOM 和 STEP 导出保持不变。"));
    displayRow->addWidget(m_meshQuality,1); displayLayout->addLayout(displayRow);
    connect(displayModes,&QComboBox::currentIndexChanged,m_view,&ViewerWidget::setDisplayMode);
    connect(m_meshQuality,&QComboBox::currentIndexChanged,this,[this](int quality){
        if(!m_view->setMeshQuality(quality)){QSignalBlocker block(m_meshQuality);m_meshQuality->setCurrentIndex(m_view->meshQuality());}
    });
    connect(m_view,&ViewerWidget::meshQualityStarted,this,[this]{
        setBusy(true,QStringLiteral("更新显示精度…"));m_progress->setValue(0);
    });
    connect(m_view,&ViewerWidget::meshQualityProgress,this,[this](int percent){
        m_progress->setValue(percent);m_status->setText(QStringLiteral("更新显示精度 %1%…").arg(percent));
    });
    connect(m_view,&ViewerWidget::meshQualityFinished,this,[this](int quality){
        setBusy(false);diagnostic(QStringLiteral("显示精度已切换为%1；精确几何、BOM 和导出不变。").arg(m_meshQuality->itemText(quality).mid(3)));
    });
    connect(m_view,&ViewerWidget::meshQualityCancelled,this,[this](int quality){
        QSignalBlocker block(m_meshQuality);m_meshQuality->setCurrentIndex(quality);
        setBusy(false,QStringLiteral("显示精度更新已停止，保留原视图。"));diagnostic(QStringLiteral("显示精度更新已停止，保留原完整视图及选择、显隐、透明度等状态。"));
    });
    connect(m_view,&ViewerWidget::sceneReady,this,[this,displayModes]{m_view->setDisplayMode(displayModes->currentIndex());});
    auto transparencyRow=new QHBoxLayout; m_transparency=slider(); m_transparency->setMaximum(95); m_transparency->setObjectName("transparencySlider");
    m_selectedTransparency=new QCheckBox(QStringLiteral("仅选中")); m_selectedTransparency->setObjectName("selectedTransparency"); transparencyRow->addWidget(m_transparency,1); transparencyRow->addWidget(m_selectedTransparency); displayLayout->addLayout(transparencyRow);
    connect(m_transparency,&QSlider::sliderPressed,this,[this]{
        if(!canChangeAppearance())return;
        finishAppearanceDrag();m_appearanceDragStart=m_view->appearanceState();
    });
    connect(m_transparency,&QSlider::sliderReleased,this,&MainWindow::finishAppearanceDrag);
    connect(m_transparency,&QSlider::valueChanged,this,[this](int value){
        if(m_syncing||!canChangeAppearance())return;
        const auto before=m_view->appearanceState();m_view->setTransparency(value,m_selectedTransparency->isChecked());
        if(m_appearanceDragStart)updateAppearanceActions();else recordAppearanceChange(before);
    });
    connect(m_selectedTransparency,&QCheckBox::toggled,this,[this](bool selectionOnly){
        if(m_syncing||!canChangeAppearance())return;
        finishAppearanceDrag();const auto before=m_view->appearanceState();
        m_view->setTransparency(m_transparency->value(),selectionOnly);recordAppearanceChange(before);
    });

    auto sectionGroup=new QGroupBox(QStringLiteral("剖切"));auto sectionLayout=new QVBoxLayout(sectionGroup);
    m_sectionPanel=new SectionPanel(this);m_sectionPanel->setEnabled(false);
    auto openSection=new QPushButton(QStringLiteral("打开剖切设置…"));openSection->setObjectName("openSectionSettings");
    sectionLayout->addWidget(openSection);
    auto sectionHint=new QLabel(QStringLiteral("标准平面 / 拾取零件平面\n旋转、偏移和本色封盖\n仅影响显示，STEP 保留完整几何"));
    sectionHint->setWordWrap(true);sectionLayout->addWidget(sectionHint);
    auto closeSection=new QPushButton(QStringLiteral("关闭剖切"));sectionLayout->addWidget(closeSection);sectionLayout->addStretch();
    m_sectionAction=viewMenu->addAction(QStringLiteral("剖切设置…"),openSection,&QPushButton::click);m_sectionAction->setObjectName("openSectionPanel");m_sectionAction->setEnabled(false);
    display->addAction(m_sectionAction);
    auto displayBackground = display->addMenu(backgroundMenu->title());
    displayBackground->addActions(backgroundMenu->actions());
    display->addSeparator();
    display->addAction(m_undoAppearanceAction);
    display->addAction(m_resetAppearanceAction);
    connect(closeSection,&QPushButton::clicked,this,[this]{m_sectionAxis->setCurrentIndex(0);});
    m_sectionAxis=m_sectionPanel->findChild<QComboBox*>("sectionAxis");
    m_sectionPosition=m_sectionPanel->findChild<QSlider*>("sectionSlider");
    m_sectionReverse=m_sectionPanel->findChild<QCheckBox*>("sectionReverse");
    m_sectionCap=m_sectionPanel->findChild<QCheckBox*>("sectionCap");
    connect(m_sectionPanel,&SectionPanel::sectionChanged,this,&MainWindow::updateSection);
    connect(m_sectionPanel,&SectionPanel::cancelPickRequested,m_view,&ViewerWidget::cancelSectionPlanePick);
    connect(m_view,&ViewerWidget::sectionPickingChanged,m_sectionPanel,&SectionPanel::setPicking);
    connect(m_view,&ViewerWidget::sectionPlanePicked,m_sectionPanel,&SectionPanel::setPickedPlane);
    connect(m_view,&ViewerWidget::sceneReady,this,[this]{m_sectionPanel->setBounds(m_view->modelBounds());});
    connect(m_sectionPanel,&SectionPanel::pickRequested,this,[this]{
        if(!canChangeAppearance())return;
        m_transformPanel->cancelPreview();m_view->finishPartDrag();m_view->setGrabMode(false);
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
        if(m_partGrabAction)m_partGrabAction->setChecked(false);
        if(m_measurementAction)m_measurementAction->setChecked(false);
        if(m_measurementPanel)m_measurementPanel->cancelForSessionSwitch();
#endif
        m_explode->setValue(0);m_view->resetPartPositions();m_view->beginSectionPlanePick();
    });
    auto colors = edit->addMenu(QStringLiteral("颜色"));
    colors->setObjectName("colorMenu");
    m_colorMode = new QActionGroup(colors);
    m_colorMode->setObjectName("colorSelectionMode");
    auto partsMode = colors->addAction(QStringLiteral("选零件"));
    auto facesMode = colors->addAction(QStringLiteral("选面"));
    for (auto action : {partsMode,facesMode}) { action->setCheckable(true); m_colorMode->addAction(action); }
    partsMode->setChecked(true);
    connect(m_colorMode,&QActionGroup::triggered,this,[this,facesMode](QAction* action){
        emit viewportPanelsRequested();if(!canChangeAppearance())return;
        const bool picking = action == facesMode;
        if(picking){m_transformPanel->cancelPreview();cancelPendingMeasurementForSessionSwitch();}
        m_view->setFaceColorPicking(picking);
    });
    connect(m_view,&ViewerWidget::faceColorPickingChanged,this,[this,facesMode,partsMode](bool active){
        (active ? facesMode : partsMode)->setChecked(true);
        updateColorActions();
    });
    colors->addSeparator();
    m_randomColorAction=colors->addAction(QStringLiteral("全局随机着色"),this,[this]{randomizeColors(QRandomGenerator::global()->generate());});
    m_randomColorAction->setObjectName("randomizeColors");
    connect(m_view,&ViewerWidget::colorFacesSelectionChanged,this,[this]{updateColorActions();});
    m_restoreAllColorsAction=new QAction(QStringLiteral("恢复全部原色"),this);m_restoreAllColorsAction->setObjectName("restoreAllColors");
    connect(m_restoreAllColorsAction,&QAction::triggered,this,[this]{if(canChangeAppearance())commitColors({},QStringLiteral("恢复全部原色"));});
    m_colorAction=colors->addAction(QStringLiteral("零件颜色…"),this,&MainWindow::choosePartColor);m_colorAction->setObjectName("setPartColor");
    m_restoreColorAction=new QAction(QStringLiteral("恢复选中零件原色"),this);m_restoreColorAction->setObjectName("restorePartColor");
    connect(m_restoreColorAction,&QAction::triggered,this,[this]{if(m_view->faceColorPicking())restoreFaceColors(m_view->selectedColorFaces());else restorePartColors(m_view->selectedOccurrences());});
    m_undoColorAction=new QAction(QStringLiteral("撤销着色"),this);m_undoColorAction->setObjectName("undoPartColor");
    m_redoColorAction=new QAction(QStringLiteral("重做着色"),this);m_redoColorAction->setObjectName("redoPartColor");
    connect(m_undoColorAction,&QAction::triggered,this,[this]{if(canChangeAppearance())m_colorHistory.undo();});
    connect(m_redoColorAction,&QAction::triggered,this,[this]{if(canChangeAppearance())m_colorHistory.redo();});
    connect(&m_colorHistory,&QUndoStack::indexChanged,this,[this]{updateColorActions();});
    colors->insertAction(m_randomColorAction,m_colorAction);
    colors->addAction(m_restoreColorAction);colors->addAction(m_restoreAllColorsAction);
    colors->addSeparator();colors->addAction(m_undoColorAction);colors->addAction(m_redoColorAction);
    viewMenu->addSeparator();viewMenu->addAction(m_colorAction);viewMenu->addAction(m_restoreColorAction);
    viewMenu->addAction(m_randomColorAction);viewMenu->addAction(m_restoreAllColorsAction);viewMenu->addAction(m_undoColorAction);viewMenu->addAction(m_redoColorAction);updateColorActions();
    const auto scrollable=[](QWidget* content){
        auto scroll=new QScrollArea;scroll->setFrameShape(QFrame::NoFrame);scroll->setWidgetResizable(true);
        scroll->setMinimumSize(0,0);
        // Ignored lets the central layout place the control strip outside its
        // parent's bottom edge, even when the scroll area has a minimum height.
        scroll->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Minimum);
        // Preserve complete labels inside the content; the viewport may shrink
        // independently and exposes scrollbars instead of truncating controls.
        content->layout()->setSizeConstraint(QLayout::SetMinAndMaxSize);
        scroll->setWidget(content);return scroll;
    };
    if(m_compactLayout){
        auto controlsLayout=new QVBoxLayout(m_controls);controlsLayout->setContentsMargins(0,0,0,0);
        controlsLayout->setSizeConstraint(QLayout::SetNoConstraint);
        auto controlTabs=new QTabWidget;controlTabs->setObjectName("viewControlTabs");
        controlTabs->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Minimum);
        m_controls->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Minimum);
        controlTabs->addTab(scrollable(explosionGroup),QStringLiteral("装配爆炸"));
        controlTabs->addTab(scrollable(displayGroup),QStringLiteral("显示与透明度"));
        controlTabs->addTab(scrollable(sectionGroup),QStringLiteral("剖切"));
        controlsLayout->addWidget(controlTabs);
        m_controls->setMinimumHeight(80);m_controls->setMaximumHeight(std::clamp(availableHeight/4,100,180));
        centerLayout->addWidget(m_controls);
    }else{
        auto controls=new QHBoxLayout(m_controls);controls->setContentsMargins(0,0,0,0);
        controls->addWidget(explosionGroup,1);controls->addWidget(displayGroup,1);controls->addWidget(sectionGroup,1);
        auto controlScroll=scrollable(m_controls);controlScroll->setObjectName("viewControlsScroll");
        controlScroll->setMinimumHeight(96);controlScroll->setMaximumHeight(190);
        centerLayout->addWidget(controlScroll);
    }
    m_controls->setEnabled(false);
    center->setObjectName("modelPage");
    m_pages=new QStackedWidget;m_pages->setObjectName("workspacePages");
    m_pages->addWidget(center);setCentralWidget(m_pages);

    auto treeDock=new QDockWidget(QStringLiteral("装配结构"),this); treeDock->setObjectName("assemblyDock");
    auto treePanel=new QWidget; auto treeLayout=new QVBoxLayout(treePanel); treeLayout->setContentsMargins(6,6,6,6);
    m_filter=new QLineEdit; m_filter->setPlaceholderText(QStringLiteral("搜索名称 / 路径")); treeLayout->addWidget(m_filter);
    m_tree=new QTreeWidget; m_tree->setObjectName("assemblyTree"); m_tree->setHeaderLabels({QStringLiteral("零件 / 装配"),QStringLiteral("类型")});
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_tree,&QTreeWidget::customContextMenuRequested,this,[this](const QPoint& position){
        if(!canChangeAppearance())return;
        auto item=m_tree->itemAt(position);
        const int occurrence=item ? item->data(0,Qt::UserRole).toInt() : -1;
        if(item&&!item->isSelected())selectionChanged({occurrence},true);
        showPartAppearanceMenu(occurrence,m_tree->viewport()->mapToGlobal(position));
    });
    m_tree->setSelectionMode(QAbstractItemView::ExtendedSelection); m_tree->setColumnWidth(0,210); treeLayout->addWidget(m_tree);
    treeDock->setWidget(treePanel); addDockWidget(Qt::LeftDockWidgetArea,treeDock);
    connect(m_filter,&QLineEdit::textChanged,this,&MainWindow::filterTree);
    connect(m_tree,&QTreeWidget::itemSelectionChanged,this,[this]{if(!m_syncing) selectionChanged(treeSelection(),true);});
    connect(m_tree,&QTreeWidget::itemChanged,this,[this](QTreeWidgetItem* item,int col){
        if(m_syncing||col!=0||item->checkState(0)==Qt::PartiallyChecked) return;
        m_view->setOccurrenceVisible(item->data(0,Qt::UserRole).toInt(),item->checkState(0)==Qt::Checked);
        scheduleBomRefresh();
    });

    auto detailDock=new QDockWidget(QStringLiteral("属性与标注"),this); detailDock->setObjectName("detailsDock");
    auto detailTabs=new QTabWidget;
    detailTabs->setObjectName(QStringLiteral("detailsTabs"));
    m_properties=table({QStringLiteral("属性"),QStringLiteral("值"),QStringLiteral("来源")}); m_properties->setColumnWidth(0,100);m_properties->setColumnWidth(1,145);
    m_properties->setObjectName("engineeringProperties");
    enableManualEditing(m_properties);
    connect(m_properties,&QTableWidget::itemChanged,this,&MainWindow::applyManualField);
    detailTabs->addTab(m_properties,QStringLiteral("工程信息"));
    auto pmiPanel=new QWidget; auto pmiLayout=new QVBoxLayout(pmiPanel); pmiLayout->setContentsMargins(4,4,4,4);
    m_pmiSummary=new QLabel(QStringLiteral("尚未读取文件")); m_pmiSummary->setWordWrap(true); pmiLayout->addWidget(m_pmiSummary);
    m_pmiTable=table({QStringLiteral("标注"),QStringLiteral("状态"),QStringLiteral("内容 / 原因")}); m_pmiTable->setObjectName("pmiTable"); m_pmiTable->setWordWrap(true); pmiLayout->addWidget(m_pmiTable);
    detailTabs->addTab(pmiPanel,QStringLiteral("PMI 标注"));
    detailTabs->addTab(m_sectionPanel,QStringLiteral("剖切设置"));
    connect(openSection,&QPushButton::clicked,this,[this,detailDock,detailTabs]{
        if(!canChangeAppearance())return;setBomPageVisible(false);detailDock->show();detailTabs->setCurrentWidget(m_sectionPanel);
    });
    m_transformPanel=new PartTransformPanel(detailTabs);detailTabs->addTab(m_transformPanel,QStringLiteral("位置编辑"));
    m_transformPanel->setSceneEnabled(false);
    connect(m_transformPanel,&PartTransformPanel::placementsChanged,this,[this]{
        if(m_view)m_view->setPlacementEdits(m_transformPanel->displayEdits());
    });
    connect(m_transformPanel,&PartTransformPanel::modifiedChanged,this,[this]{setWindowModified(hasPlacementChanges());emit stateChanged();});
    connect(detailTabs,&QTabWidget::currentChanged,this,[this,detailTabs](int index){
        if(detailTabs->widget(index)!=m_sectionPanel)m_view->cancelSectionPlanePick();
        if(detailTabs->widget(index)!=m_transformPanel)m_transformPanel->cancelPreview();
        else if(m_transformAction->isEnabled())openPlacementPanel();
    });
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    m_measurementPanel=new MeasurementPanel(m_view,m_jobs,m_owner,detailTabs);
    m_measurementPanel->setObjectName(QStringLiteral("measurementPanel"));
    const int measurementTab=detailTabs->addTab(m_measurementPanel,QStringLiteral("测量"));
    const int recordsTab=detailTabs->addTab(m_measurementPanel->recordsPage(),QStringLiteral("测量记录"));
    detailDock->setMinimumWidth(340);
    connect(m_measurementPanel,&MeasurementPanel::showRecordsRequested,this,[detailTabs,recordsTab]{detailTabs->setCurrentIndex(recordsTab);});
    m_measurementAction=toolbar->addAction(QStringLiteral("测量"));
    m_measurementAction->setObjectName(QStringLiteral("toggleMeasurement"));
    m_measurementAction->setCheckable(true);m_measurementAction->setEnabled(false);
    m_measurementAction->setToolTip(QStringLiteral("测量点、线、面、体；半径与直径可独立测量，多条结果与标注持续保留。"));
    viewMenu->addAction(m_measurementAction);
    connect(m_measurementAction,&QAction::toggled,this,[this,detailTabs,measurementTab](bool enabled){
        if(enabled){
            setBomPageVisible(false);
            if(m_bomPageAction->isChecked()){QSignalBlocker block(m_bomPageAction);m_bomPageAction->setChecked(false);}
            if(m_partGrabAction)m_partGrabAction->setChecked(false);
            m_view->setGrabMode(false);
            if(auto dock=findChild<QDockWidget*>(QStringLiteral("detailsDock")))dock->show();
            detailTabs->setCurrentIndex(measurementTab);
        }
        m_measurementPanel->setPickingEnabled(enabled);
        updatePartGrabState();emit stateChanged();
    });
    connect(m_measurementPanel,&MeasurementPanel::pickingEnabledChanged,this,[this](bool enabled){
        QSignalBlocker block(m_measurementAction);m_measurementAction->setChecked(enabled);
        if(enabled){if(m_partGrabAction)m_partGrabAction->setChecked(false);m_view->setGrabMode(false);}
    });
    connect(detailTabs,&QTabWidget::currentChanged,this,[this,measurementTab](int index){
        if(index!=measurementTab&&m_measurementAction->isChecked())m_measurementAction->setChecked(false);
    });
#endif
    toolbar->addGroup(exports,"exportCommands");
    toolbar->finishGroups();
    auto detailPanel=new QWidget;auto detailLayout=new QVBoxLayout(detailPanel);
    detailLayout->setContentsMargins(6,6,6,6);
    // Keep one page stack and its existing signals, with three entries per row.
    // Both rows stay visible when the dock is narrow; selection never moves rows.
    detailTabs->tabBar()->hide();
    auto detailNavigation=new QWidget(detailPanel);
    detailNavigation->setObjectName(QStringLiteral("detailsNavigation"));
    auto navigationLayout=new QGridLayout(detailNavigation);
    navigationLayout->setContentsMargins(0,0,0,0);navigationLayout->setSpacing(3);
    auto navigationGroup=new QButtonGroup(detailNavigation);
    navigationGroup->setExclusive(true);
    for(int index=0;index<detailTabs->count();++index){
        auto button=new QPushButton(detailTabs->tabText(index),detailNavigation);
        button->setObjectName(QStringLiteral("detailsPageButton%1").arg(index));
        button->setCheckable(true);button->setChecked(index==detailTabs->currentIndex());
        button->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Fixed);
        navigationGroup->addButton(button,index);
        navigationLayout->addWidget(button,index/3,index%3);
    }
    for(int column=0;column<3;++column)navigationLayout->setColumnStretch(column,1);
    connect(navigationGroup,&QButtonGroup::idClicked,detailTabs,&QTabWidget::setCurrentIndex);
    connect(detailTabs,&QTabWidget::currentChanged,detailNavigation,[navigationGroup](int index){
        if(auto button=navigationGroup->button(index))button->setChecked(true);
    });
    detailLayout->addWidget(detailNavigation);detailLayout->addWidget(detailTabs,1);
    auto hintGroup=new QGroupBox(QStringLiteral("三维操作"));auto hintLayout=new QVBoxLayout(hintGroup);
    hintGroup->setObjectName(QStringLiteral("viewOperationHints"));
    hintLayout->addWidget(hint);detailLayout->addWidget(hintGroup);
    detailDock->setWidget(detailPanel);
    addDockWidget(Qt::RightDockWidgetArea,detailDock);
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    connect(detailTabs,&QTabWidget::currentChanged,this,[this,detailTabs,hintGroup,measurementTab,recordsTab](int index){
        hintGroup->setVisible(index!=measurementTab&&index!=recordsTab);
        if(index==measurementTab&&m_measurementAction->isEnabled())m_measurementPanel->setPickingEnabled(true);
    });
    connect(detailDock,&QDockWidget::visibilityChanged,this,[this,detailDock](bool visible){
        if(!visible&&detailDock->isHidden()&&m_measurementAction)m_measurementAction->setChecked(false);
    });
#endif
    connect(m_pmiTable,&QTableWidget::cellDoubleClicked,this,[this](int row,int){
        if(row<0||size_t(row)>=m_pmi.records.size()) return; const auto& record=m_pmi.records[size_t(row)];
        auto dialog=new QMessageBox(QMessageBox::Information,record.name,record.semanticText+"\n\n"+record.reason,QMessageBox::Ok,this);
        dialog->setAttribute(Qt::WA_DeleteOnClose); dialog->setDetailedText(record.semanticDetails); dialog->open();
    });

    auto bottomTabs=new QTabWidget;
    m_bom=table({QStringLiteral("名称"),QStringLiteral("编号"),QStringLiteral("数量"),QStringLiteral("材料"),QStringLiteral("密度 kg/m³"),QStringLiteral("X mm"),QStringLiteral("Y mm"),QStringLiteral("Z mm"),QStringLiteral("体积 mm³"),QStringLiteral("面积 mm²"),QStringLiteral("质量 kg")});
    m_bom->setObjectName("bomTable");m_bom->setSelectionMode(QAbstractItemView::ExtendedSelection); bottomTabs->addTab(m_bom,QStringLiteral("零件汇总"));
    m_diagnostics=new QTextEdit; m_diagnostics->setReadOnly(true); m_diagnostics->setObjectName("diagnostics"); bottomTabs->addTab(m_diagnostics,QStringLiteral("诊断与日志"));
    enableManualEditing(m_bom);
    connect(m_bom,&QTableWidget::itemChanged,this,&MainWindow::applyManualField);
    bottomTabs->setObjectName("bomPageTabs");
    auto bomPage=new QWidget;bomPage->setObjectName("bomPage");auto bomPageLayout=new QVBoxLayout(bomPage);
    bomPageLayout->setContentsMargins(12,12,12,12);
    auto pageHeader=new QHBoxLayout;auto back=new QPushButton(QStringLiteral("返回三维"));back->setObjectName("returnToModel");
    connect(back,&QPushButton::clicked,this,[this]{m_bomPageAction->setChecked(false);});
    auto pageTitle=new QLabel(QStringLiteral("BOM 与导入诊断"));pageTitle->setStyleSheet(QStringLiteral("font-size:18px;font-weight:600;"));
    pageHeader->addWidget(back);pageHeader->addWidget(pageTitle);pageHeader->addStretch();
    m_bomScopeSummary=new QLabel;m_bomScopeSummary->setObjectName("bomScopeSummary");m_bomScopeSummary->setWordWrap(true);
    m_bomScopeSummary->setText(QStringLiteral("清单和导出范围由左侧零件 / 装配勾选框决定；导入诊断记录整份文件的读取结果。"));
    bomPageLayout->addLayout(pageHeader);bomPageLayout->addWidget(m_bomScopeSummary);bomPageLayout->addWidget(bottomTabs,1);m_pages->addWidget(bomPage);
    for(auto dock:{treeDock,detailDock})viewMenu->addAction(dock->toggleViewAction());
    viewMenu->addAction(m_bomPageAction);viewMenu->addSeparator();
    viewMenu->addAction(QStringLiteral("专注三维（隐藏面板）"),[this,treeDock,detailDock]{
        m_bomPageAction->setChecked(false);for(auto dock:{treeDock,detailDock})dock->hide();
    });
    viewMenu->addAction(QStringLiteral("恢复完整布局"),[this,treeDock,detailDock]{
        m_bomPageAction->setChecked(false);
        for(auto dock:{treeDock,detailDock}){dock->setFloating(false);removeDockWidget(dock);}
        addDockWidget(Qt::LeftDockWidgetArea,treeDock);addDockWidget(Qt::RightDockWidgetArea,detailDock);
        for(auto dock:{treeDock,detailDock})dock->show();
        resizeDocks({treeDock,detailDock},{255,m_measurementPanel?360:320},Qt::Horizontal);
    });
    if(m_compactLayout){
        treeDock->hide();
        resizeDocks({detailDock},{m_measurementPanel?360:std::min(300,(screen()?screen()->availableGeometry().width():900)/3)},Qt::Horizontal);
    }
    connect(m_bom,&QTableWidget::itemSelectionChanged,this,[this]{
        if(m_syncing||!m_document) return; std::vector<int> selected;
        const auto included=checkedLeafOccurrences();
        for(const auto& row:m_bom->selectionModel()->selectedRows()) {
            if(row.row()<0||size_t(row.row())>=m_bomPartIndices.size())continue;
            for(int index:included)if(m_document->occurrences[size_t(index)].partIndex==m_bomPartIndices[size_t(row.row())])selected.push_back(index);
        }
        selectionChanged(selected,true);
    });
    connect(m_view,&ViewerWidget::selectionChanged,this,[this](const std::vector<int>& indices){selectionChanged(indices,false);});
    connect(m_view,&ViewerWidget::message,this,&MainWindow::diagnostic);
    connect(m_view,&ViewerWidget::pmiPresentationFailed,this,[this](const QString& id,const QString& error){
        for(size_t i=0;i<m_pmi.records.size();++i){auto& record=m_pmi.records[i];if(record.id!=id)continue;
            record.status=PmiStatus::Failed;record.reason+=QStringLiteral(" 三维显示失败：")+error;
            cell(m_pmiTable,int(i),1,pmiStatusText(record.status));
            cell(m_pmiTable,int(i),2,record.semanticText+"\n"+record.reason);
            if(m_document)m_document->diagnostics.append(QStringLiteral("PMI %1 显示失败：%2").arg(record.name,error));
        }
        const auto failed=std::count_if(m_pmi.records.begin(),m_pmi.records.end(),[](const auto& record){return record.status==PmiStatus::Failed;});
        m_pmiSummary->setText(QStringLiteral("识别 %1 项，显示失败 %2 项。\n请查看逐项状态；源标注完整性未确认。").arg(m_pmi.records.size()).arg(failed));
    });
    connect(m_view,&ViewerWidget::sceneProgress,this,[this](int percent){
        m_progress->setValue(percent);m_status->setText(QStringLiteral("生成三维显示 %1%…").arg(percent));
    });
    connect(m_view,&ViewerWidget::sceneBuildCancelled,this,[this]{
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
        m_partGrabSceneReady=false;
#endif
        setBusy(false,QStringLiteral("已停止生成三维显示；可导出已读取的 BOM 或重新打开文件。"));
        diagnostic(QStringLiteral("用户取消了三维显示生成，已清除部分显示，源文件未修改。"));
        if(m_embedded&&!m_closePending){m_importError->setText(QStringLiteral("三维显示生成已取消；可导出已读取的 BOM，或点击重试读取恢复模型。"));m_importFailure->show();}
    });
    connect(m_view,&ViewerWidget::sceneReady,this,[this]{
        m_placementSceneReady=true;updatePlacementActions();
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
        m_partGrabSceneReady=true;
#endif
        setBusy(false); diagnostic(QStringLiteral("模型显示完成，用时 %1 秒。").arg(number(m_loadTimer.elapsed()/1000.0)));
        const auto loadMs=m_loadTimer.elapsed();
        if(!m_smokeDirectory.isEmpty())QTimer::singleShot(300,this,[this,loadMs]{startSmokeCapture(loadMs);});
    });
    m_status=new QLabel(QStringLiteral("完全离线 · 文件不上传"));m_status->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);statusBar()->addWidget(m_status,1);
    m_status->setTextFormat(Qt::PlainText);
    m_progress=new TaskProgressBar;
    m_progress->setMaximumWidth(480);
    statusBar()->addPermanentWidget(m_progress,1);
    m_cancel=new QPushButton(QStringLiteral("取消"));m_cancel->hide();statusBar()->addPermanentWidget(m_cancel);
    m_cancel->setObjectName("cancelTask");
    addAuthorSignature(statusBar());
    connect(m_cancel,&QPushButton::clicked,this,[this]{
        if(m_taskPending&&m_cancelFlag){m_jobs->cancelOwner(m_owner);m_status->setText(QStringLiteral("已请求取消，等待当前 CAD 操作安全结束…"));m_cancel->setEnabled(false);return;}
        if(m_worker&&m_cancelFlag){m_cancelFlag->store(true);m_status->setText(QStringLiteral("已请求取消，等待当前 CAD 操作安全结束…"));m_cancel->setEnabled(false);}
        else m_view->cancelSceneBuild();
    });
    if(!m_compactLayout){
        resizeDocks({treeDock,detailDock},{255,m_measurementPanel?360:320},Qt::Horizontal);
    }
    setStyleSheet(QString::fromUtf8(
        "QMainWindow{background:#eef2f7;} QToolBar{spacing:7px;padding:7px;background:#fff;border-bottom:1px solid #dae1ec;}"
        "QDockWidget::title{background:#e5ebf4;padding:7px;color:#283b52;font-weight:600;}"
        "QTreeWidget,QTableWidget,QTextEdit{background:#fff;alternate-background-color:#f6f8fb;gridline-color:#e8edf4;border:1px solid #dae1ec;}"
        "QHeaderView::section{background:#f0f4f9;padding:6px;border:none;border-bottom:1px solid #d5dfea;}"
        "QGroupBox{font-weight:600;border:1px solid #d4deeb;border-radius:5px;margin-top:9px;padding-top:8px;}"
        "QGroupBox::title{subcontrol-origin:margin;left:10px;padding:0 4px;}"
        "QPushButton{padding:5px 11px;} QComboBox,QLineEdit{padding:5px;}"
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
        "QToolButton#partGrabButton{padding:3px 7px;border:1px solid #c5d2e3;border-radius:4px;background:#f0f4f9;color:#233a56;}"
        "QToolButton#partGrabButton:checked{background:#2f6cb0;border-color:#2f6cb0;color:#fff;}"
        "QToolButton#partGrabButton:disabled{color:#929dab;border-color:#dae1ec;}"
#endif
        "QLabel#documentSummary{font-size:14px;color:#233a56;padding:5px;} QLabel#interactionHint{color:#60758b;padding:2px;}"
    ));
    // Measure after the style has supplied the real combo/button/group margins.
    // Reserve horizontal-scrollbar space as well, so narrowing the window never
    // hides the lower row of controls. All measurements are logical pixels.
    m_controls->ensurePolished();
    for(auto group:{explosionGroup,displayGroup,sectionGroup}){
        group->ensurePolished();group->layout()->activate();
    }
    m_controls->layout()->activate();
    const int scrollbarHeight=style()->pixelMetric(QStyle::PM_ScrollBarExtent);
    if(auto scroll=findChild<QScrollArea*>(QStringLiteral("viewControlsScroll"))){
        const int height=m_controls->minimumSizeHint().height()+scrollbarHeight+2*scroll->frameWidth();
        scroll->setFixedHeight(height);
    }else if(auto tabs=findChild<QTabWidget*>(QStringLiteral("viewControlTabs"))){
        tabs->ensurePolished();
        const int contentHeight=std::max({explosionGroup->minimumSizeHint().height(),
            displayGroup->minimumSizeHint().height(),sectionGroup->minimumSizeHint().height()});
        m_controls->setFixedHeight(contentHeight+tabs->tabBar()->sizeHint().height()+scrollbarHeight+4);
    }
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    updatePartGrabState();
#endif
}

#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
void MainWindow::updatePartGrabState()
{
    if(!m_partGrabAction||!m_view)return;
    const bool enabled=m_partGrabSceneReady&&m_document&&!m_busy&&!m_closePending;
    m_partGrabAction->setEnabled(enabled);
    if(m_resetPartPositionsButton)m_resetPartPositionsButton->setEnabled(enabled);
    const bool grabbing=m_view->grabMode();
    if(m_partGrabAction->isChecked()!=grabbing){QSignalBlocker block(m_partGrabAction);m_partGrabAction->setChecked(grabbing);}
    if(m_partGrabHint)m_partGrabHint->setText((grabbing?
        QStringLiteral("抓手开启：左键拖动零件\n松开保留位置；关闭后左键旋转\n"):
        QStringLiteral("抓手关闭：左键旋转\n开启抓手：左键拖动零件并摆放\n"))+
        QStringLiteral("右键单击：零件菜单\n右键拖拽平移 · 滚轮缩放\n双击 / F：适配窗口\n装配爆炸“复位”：恢复零件位置\n外观还原：临时透明与隐藏"));
}
#endif

bool MainWindow::canChangeAppearance() const
{
    return m_view&&m_document&&!m_busy&&!m_closePending;
}

void MainWindow::isolateSelection()
{
    if(!canChangeAppearance()||m_view->selectedOccurrences().empty())return;
    finishAppearanceDrag();
    const auto before=m_view->appearanceState();
    m_view->isolateSelection();
    const auto& selected=m_view->selectedOccurrences();
    QSignalBlocker block(m_tree);
    for(size_t i=0;i<m_treeItems.size();++i) {
        if(m_document->occurrences[i].partIndex<0)continue;
        const bool show=std::binary_search(selected.begin(),selected.end(),int(i));
        m_treeItems[i]->setCheckState(0,show?Qt::Checked:Qt::Unchecked);
    }
    recordAppearanceChange(before);
    scheduleBomRefresh();
}

void MainWindow::showAllOccurrences()
{
    if(!canChangeAppearance())return;
    finishAppearanceDrag();
    const auto before=m_view->appearanceState();
    m_view->showAll();
    m_view->fitAll();
    QSignalBlocker block(m_tree);
    for(auto item:m_treeItems)item->setCheckState(0,Qt::Checked);
    recordAppearanceChange(before);
    scheduleBomRefresh();
}

void MainWindow::updateAppearanceActions()
{
    if(!m_undoAppearanceAction||!m_resetAppearanceAction||!m_view)return;
    const auto current=m_view->appearanceState();
    const bool pending=m_appearanceDragStart&&*m_appearanceDragStart!=current;
    const bool hasHistory=!m_appearanceHistory.empty()||pending;
    const bool enabled=canChangeAppearance();
    m_showAllAction->setEnabled(enabled);
    m_undoAppearanceAction->setEnabled(enabled&&hasHistory);
    m_resetAppearanceAction->setEnabled(enabled&&(hasHistory||current!=TemporaryAppearance{}));
}

void MainWindow::refreshAppearanceUi()
{
    if(m_document){
        QSignalBlocker block(m_tree);
        const auto hiddenIcon=style()->standardIcon(QStyle::SP_TitleBarShadeButton);
        for(size_t i=0;i<m_treeItems.size()&&i<m_document->occurrences.size();++i){
            const auto& occurrence=m_document->occurrences[i];
            if(occurrence.partIndex<0)continue;
            const bool hidden=m_view->isOccurrenceTemporarilyHidden(int(i));
            auto item=m_treeItems[i];item->setIcon(0,hidden?hiddenIcon:QIcon());
            item->setToolTip(0,occurrence.path+(hidden?QStringLiteral(
                "\n仅三维隐藏，仍参与 BOM；实际统计与导出以勾选状态为准。\n使用“还原一步”或“全部复原”恢复临时显示。"):QString()));
        }
    }
    updateAppearanceActions();
}

void MainWindow::recordAppearanceChange(const TemporaryAppearance& before)
{
    if(before!=m_view->appearanceState()){
        constexpr size_t maxHistory=100;
        if(m_appearanceHistory.size()==maxHistory)m_appearanceHistory.erase(m_appearanceHistory.begin());
        m_appearanceHistory.push_back(before);
    }
    refreshAppearanceUi();
}

void MainWindow::finishAppearanceDrag()
{
    if(!m_appearanceDragStart)return;
    const auto before=std::move(*m_appearanceDragStart);m_appearanceDragStart.reset();
    recordAppearanceChange(before);
}

void MainWindow::applyAppearanceSnapshot(const TemporaryAppearance& state)
{
    QSignalBlocker sliderBlock(m_transparency),selectedBlock(m_selectedTransparency);
    m_transparency->setValue(state.transparency);m_selectedTransparency->setChecked(state.selectionOnly);
    m_view->applyAppearanceState(state);
    refreshAppearanceUi();
}

void MainWindow::undoAppearance()
{
    if(!canChangeAppearance())return;
    finishAppearanceDrag();
    if(m_appearanceHistory.empty())return;
    const auto state=std::move(m_appearanceHistory.back());m_appearanceHistory.pop_back();
    applyAppearanceSnapshot(state);
}

void MainWindow::resetAppearance()
{
    if(!canChangeAppearance())return;
    m_appearanceDragStart.reset();m_appearanceHistory.clear();
    applyAppearanceSnapshot({});
}

void MainWindow::dismissAppearanceMenu()
{
    ++m_appearanceMenuGeneration;
    if(!m_partAppearanceMenu)return;
    m_partAppearanceMenu->setObjectName(QStringLiteral("closedPartAppearanceMenu"));
    m_partAppearanceMenu->close();m_partAppearanceMenu->deleteLater();m_partAppearanceMenu.clear();
}

void MainWindow::clearAppearanceForNewDocument()
{
    dismissAppearanceMenu();m_appearanceDragStart.reset();m_appearanceHistory.clear();
    applyAppearanceSnapshot({});
}

void MainWindow::showPartAppearanceMenu(int occurrence,const QPoint& globalPosition)
{
    if(!canChangeAppearance())return;
    finishAppearanceDrag();dismissAppearanceMenu();
    auto menu=new QMenu(this);menu->setObjectName(QStringLiteral("partAppearanceMenu"));m_partAppearanceMenu=menu;
    auto isolate=menu->addAction(QStringLiteral("隔离选中"));
    isolate->setObjectName("isolateSelection");
    isolate->setEnabled(occurrence>=0&&!m_view->selectedOccurrences().empty());
    auto showAll=menu->addAction(m_showAllAction->text());
    showAll->setObjectName("showAllOccurrences");
    menu->addSeparator();
    auto placement=menu->addAction(QStringLiteral("移动 / 旋转…"));placement->setObjectName("partEditPlacement");
    placement->setEnabled(occurrence>=0&&!m_busy&&m_placementSceneReady);
    menu->addSeparator();
    auto transparent=menu->addAction(QStringLiteral("透明显示（70%）"));transparent->setObjectName(QStringLiteral("makePartTransparent70"));
    auto hide=menu->addAction(QStringLiteral("隐藏零件"));hide->setObjectName(QStringLiteral("hidePart"));
    const bool partAvailable=occurrence>=0&&size_t(occurrence)<m_document->occurrences.size()
        &&m_document->occurrences[size_t(occurrence)].partIndex>=0&&m_view->isOccurrenceDisplayed(occurrence);
    transparent->setEnabled(partAvailable);hide->setEnabled(partAvailable);
    menu->addSeparator();
    auto undo=menu->addAction(QStringLiteral("还原一步"));undo->setObjectName(QStringLiteral("undoAppearance"));
    auto reset=menu->addAction(QStringLiteral("全部复原"));reset->setObjectName(QStringLiteral("resetAllAppearance"));
    const QPointer<MainWindow> self(this);const QPointer<QMenu> menuGuard(menu);
    const std::weak_ptr<CadDocument> document=m_document;
    const quint64 generation=m_appearanceMenuGeneration;
    const auto validMenu=[self,menuGuard,document,generation]{
        return self&&menuGuard&&self->m_partAppearanceMenu==menuGuard
            &&self->m_appearanceMenuGeneration==generation&&document.lock()==self->m_document
            &&self->canChangeAppearance();
    };
    connect(isolate,&QAction::triggered,this,[self,validMenu,occurrence]{
        if(validMenu()&&occurrence>=0)self->isolateSelection();
    });
    connect(showAll,&QAction::triggered,this,[self,validMenu]{
        if(validMenu())self->showAllOccurrences();
    });
    connect(placement,&QAction::triggered,this,[self,validMenu,occurrence]{
        if(!validMenu()||occurrence<0)return;
        self->selectionChanged({occurrence},true);
        self->openPlacementPanel();
    });
    menu->addSeparator();
    const auto validPart=[self,validMenu,occurrence]{
        return validMenu()&&occurrence>=0
            &&size_t(occurrence)<self->m_document->occurrences.size()
            &&self->m_document->occurrences[size_t(occurrence)].partIndex>=0
            &&self->m_view->isOccurrenceDisplayed(occurrence);
    };
    for(auto source:{m_colorAction,m_restoreColorAction,m_undoColorAction,m_redoColorAction}){
        auto proxy=menu->addAction(source->text());proxy->setEnabled(source->isEnabled());
        connect(proxy,&QAction::triggered,this,[validMenu,source]{if(validMenu()&&source->isEnabled())source->trigger();});
        connect(source,&QAction::changed,proxy,[validMenu,source,proxy]{proxy->setEnabled(validMenu()&&source->isEnabled());});
    }
    // Popup actions are session-bound proxies. The persistent toolbar/native
    // actions cannot guard against a dismissed menu's delayed activation.
    undo->setEnabled(m_undoAppearanceAction->isEnabled());reset->setEnabled(m_resetAppearanceAction->isEnabled());
    connect(m_undoAppearanceAction,&QAction::changed,undo,[self,validMenu,undo]{
        undo->setEnabled(validMenu()&&self->m_undoAppearanceAction->isEnabled());
    });
    connect(m_resetAppearanceAction,&QAction::changed,reset,[self,validMenu,reset]{
        reset->setEnabled(validMenu()&&self->m_resetAppearanceAction->isEnabled());
    });
    connect(undo,&QAction::triggered,this,[self,validMenu]{if(validMenu())self->undoAppearance();});
    connect(reset,&QAction::triggered,this,[self,validMenu]{if(validMenu())self->resetAppearance();});
    connect(transparent,&QAction::triggered,this,[self,validPart,occurrence]{
        if(!validPart())return;
        self->finishAppearanceDrag();const auto before=self->m_view->appearanceState();
        self->m_view->setOccurrenceTemporaryTransparency(occurrence,70);self->recordAppearanceChange(before);
    });
    connect(hide,&QAction::triggered,this,[self,validPart,occurrence]{
        if(!validPart())return;
        self->finishAppearanceDrag();const auto before=self->m_view->appearanceState();
        self->m_view->setOccurrenceTemporarilyHidden(occurrence,true);self->recordAppearanceChange(before);
    });
    connect(menu,&QMenu::aboutToHide,menu,&QObject::deleteLater);
    menu->popup(globalPosition);
}

void MainWindow::setBomPageVisible(bool visible)
{
    if(visible)emit viewportPanelsRequested();
    if(!m_pages || (m_pages->currentIndex()==1)==visible)return;
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    m_view->finishPartDrag();
#endif
    commitManualEditor();
    auto assembly=findChild<QDockWidget*>(QStringLiteral("assemblyDock"));
    auto details=findChild<QDockWidget*>(QStringLiteral("detailsDock"));
    if(visible){
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
        if(m_measurementAction)m_measurementAction->setChecked(false);
#endif
        refreshBom();
        m_assemblyDockWasVisible=!assembly->isHidden();m_detailsDockWasVisible=!details->isHidden();
        for(auto dock:{assembly,details}){dock->hide();dock->toggleViewAction()->setEnabled(false);}
        m_pages->setCurrentIndex(1);
    }else{
        m_pages->setCurrentIndex(0);
        assembly->setVisible(m_assemblyDockWasVisible);details->setVisible(m_detailsDockWasVisible);
        for(auto dock:{assembly,details})dock->toggleViewAction()->setEnabled(true);
    }
}

std::vector<int> MainWindow::checkedLeafOccurrences() const
{
    std::vector<int> included;
    if(!m_document)return included;
    for(size_t index=0;index<m_treeItems.size();++index)
        if(m_document->occurrences[index].partIndex>=0&&m_treeItems[index]->checkState(0)==Qt::Checked)
            included.push_back(int(index));
    return included;
}

std::shared_ptr<CadDocument> MainWindow::processingDocument() const
{
    if(!m_document)return {};
    auto result=std::make_shared<CadDocument>(scopedBomDocument(*m_document,checkedLeafOccurrences()));
    result->diagnostics.append(QStringLiteral("本次清单与导出仅包含左侧勾选的叶级零件实例，数量按勾选实例累计；未勾选项不计入。导入诊断仍反映整份文件的读取情况。"));
    return result;
}

void MainWindow::scheduleBomRefresh()
{
    if(m_bomRefreshPending||m_closePending)return;
    m_bomRefreshPending=true;
    QTimer::singleShot(0,this,[this]{m_bomRefreshPending=false;refreshBom();});
}

void MainWindow::refreshBom()
{
    if(!m_document||m_closePending)return;
    const bool wasSyncing=m_syncing;m_syncing=true;
    QSignalBlocker block(m_bom);
    std::vector<int> quantities(m_document->parts.size(),0);
    const auto included=checkedLeafOccurrences();
    for(int index:included)++quantities[size_t(m_document->occurrences[size_t(index)].partIndex)];
    m_bomPartIndices.clear();
    for(size_t part=0;part<quantities.size();++part)if(quantities[part]>0)m_bomPartIndices.push_back(int(part));
    m_bom->setRowCount(int(m_bomPartIndices.size()));
    m_bom->clearSelection();
    for(size_t row=0;row<m_bomPartIndices.size();++row){
        const int partIndex=m_bomPartIndices[row];const auto& part=m_document->parts[size_t(partIndex)];
        const auto material=effectiveMaterial(part);const auto density=effectiveDensity(part);
        const QStringList values{part.name,part.number,QString::number(quantities[size_t(partIndex)]),
            material.isEmpty()?QStringLiteral("双击填写"):material,density?number(*density):QStringLiteral("双击填写"),
            part.bboxValid?number(part.bboxMm[0]):QStringLiteral("不可计算"),part.bboxValid?number(part.bboxMm[1]):QStringLiteral("不可计算"),
            part.bboxValid?number(part.bboxMm[2]):QStringLiteral("不可计算"),optionalNumber(part.volumeMm3),optionalNumber(part.areaMm2),optionalNumber(effectiveMass(part))};
        for(int col=0;col<values.size();++col){cell(m_bom,int(row),col,values[col]);m_bom->item(int(row),col)->setData(Qt::UserRole,partIndex);}
        editableField(m_bom->item(int(row),3),partIndex,1,material,materialEditable(part),part.manualMaterial?QStringLiteral("人工输入"):materialEditable(part)?QStringLiteral("文件未提供"):QStringLiteral("文件"));
        editableField(m_bom->item(int(row),4),partIndex,2,density?number(*density):QString(),densityEditable(part),part.manualDensityKgM3?QStringLiteral("人工输入"):densityEditable(part)?QStringLiteral("文件未提供"):QStringLiteral("文件/单位换算"));
    }
    m_bom->resizeColumnsToContents();m_bom->setColumnWidth(0,180);
    m_bomScopeSummary->setText(QStringLiteral("已勾选 %1 种零件 / %2 个实例 · 双击缺失材料、密度填写（kg/m³；仅本次文件会话，参与质量计算）\n清单和导出仅处理勾选项；导入诊断记录整份文件的读取结果。")
        .arg(m_bomPartIndices.size()).arg(included.size()));
    const auto selectedParts=m_currentSelection.empty()?std::vector<int>{}:selectedPartIndices(*m_document,m_currentSelection);
    for(size_t row=0;row<m_bomPartIndices.size();++row)
        if(std::find(selectedParts.begin(),selectedParts.end(),m_bomPartIndices[row])!=selectedParts.end())
            m_bom->selectionModel()->select(m_bom->model()->index(int(row),0),QItemSelectionModel::Select|QItemSelectionModel::Rows);
    m_bomAction->setEnabled(!m_busy&&!included.empty());m_partsAction->setEnabled(!m_busy&&!included.empty());
    m_syncing=wasSyncing;
}

void MainWindow::applyManualField(QTableWidgetItem* item)
{
    if(m_syncing||m_busy||!m_document||!item||!(item->flags()&Qt::ItemIsEditable))return;
    const int field=item->data(FieldRole).toInt();const int partIndex=item->data(Qt::UserRole).toInt();
    if((field!=1&&field!=2)||partIndex<0||size_t(partIndex)>=m_document->parts.size())return;
    auto& part=m_document->parts[size_t(partIndex)];QString error;
    const bool accepted=field==1?setManualMaterial(part,item->text()):setManualDensity(part,item->text(),&error);
    if(accepted)m_status->setText(QStringLiteral("人工属性已更新；同一定义的实例共享输入，质量按有效体积和密度计算。"));
    else m_status->setText(error.isEmpty()?QStringLiteral("文件提供的属性保留原值。"):error);
    // Wait for the delegate to finish committing before replacing table items.
    QTimer::singleShot(0,this,[this]{refreshBom();showProperties(m_currentSelection);});
}

void MainWindow::commitManualEditor()
{
    // Tab switches can happen before the slider's normal release signal.
    finishAppearanceDrag();dismissAppearanceMenu();
    auto focused=qobject_cast<QLineEdit*>(QApplication::focusWidget());
    for(auto table:{m_properties,m_bom}){
        auto editor=focused&&table->isAncestorOf(focused)?focused:nullptr;
        // A programmatic tab change may already have moved focus or hidden the
        // ancestor page when currentChanged is emitted. The delegate editor is
        // still a table child until its queued close event is processed.
        if(!editor)for(auto candidate:table->findChildren<QLineEdit*>())if(!candidate->isHidden()){editor=candidate;break;}
        if(!editor)continue;
        auto delegate=table->itemDelegate();
        delegate->commitData(editor);
        delegate->closeEditor(editor,QAbstractItemDelegate::NoHint);
        return;
    }
}

QMenu* MainWindow::documentViewMenu() const { return menuBar()->findChild<QMenu*>(QStringLiteral("viewMenu")); }
QMenu* MainWindow::documentHelpMenu() const { return menuBar()->findChild<QMenu*>(QStringLiteral("helpMenu")); }

void MainWindow::cancelPendingMeasurementForSessionSwitch()
{
    m_transformPanel->cancelPreview();m_view->cancelSectionPlanePick();m_view->setFaceColorPicking(false);
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    if(m_measurementPanel)m_measurementPanel->cancelForSessionSwitch();
#endif
}

void MainWindow::requestSessionClose()
{
    if(m_closePending)return;
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    if(m_measurementPanel)m_measurementPanel->prepareClose();
    m_view->finishPartDrag();
#endif
    m_closePending=true;hide();setEnabled(false);
    dismissAppearanceMenu();m_appearanceDragStart.reset();m_appearanceHistory.clear();updateAppearanceActions();
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    updatePartGrabState();
#endif
    if(m_cancelFlag)m_cancelFlag->store(true);
    m_view->requestSessionClose();
    if(m_jobs)m_jobs->cancelOwner(m_owner);
    finishSessionClose();
}

void MainWindow::finishSessionClose()
{
    if(!m_closePending||m_closeReady||m_taskPending||(m_jobs&&m_jobs->hasJobs(m_owner))||m_view->hasPendingWork())return;
    m_closeReady=true;m_busy=false;emit closeReady();
}

void MainWindow::showEvent(QShowEvent* event)
{
    QMainWindow::showEvent(event);
    if(!m_embedded||m_layoutInitialized)return;
    m_layoutInitialized=true;
    // Embedded pages obtain their real width only after QTabWidget lays out
    // the stack. Earlier resizeDocks calls can otherwise collapse both sides.
    QTimer::singleShot(0,this,[this]{
        if(m_closePending)return;
        auto assembly=findChild<QDockWidget*>(QStringLiteral("assemblyDock"));
        auto details=findChild<QDockWidget*>(QStringLiteral("detailsDock"));
        resizeDocks({assembly,details},{255,m_measurementPanel?360:320},Qt::Horizontal);
    });
}

void MainWindow::setBusy(bool busy,const QString& label)
{
    if(m_closePending)return;
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    if(busy)m_view->finishPartDrag();
#endif
    if(busy){m_view->cancelSectionPlanePick();finishAppearanceDrag();dismissAppearanceMenu();if(m_transformPanel)m_transformPanel->cancelPreview();}
    m_busy=busy; m_openAction->setEnabled(!busy);m_bomAction->setEnabled(!busy&&bool(m_document));m_partsAction->setEnabled(!busy&&bool(m_document));
    const bool hasIncluded=m_document&&!checkedLeafOccurrences().empty();
    m_bomAction->setEnabled(!busy&&hasIncluded);m_partsAction->setEnabled(!busy&&hasIncluded);
    m_properties->setEnabled(!busy);
    m_controls->setEnabled(!busy&&bool(m_document));m_tree->setEnabled(!busy);m_bom->setEnabled(!busy);
    if(auto toolbar=findChild<QToolBar*>(QStringLiteral("mainToolbar")))toolbar->setEnabled(!busy);
    if (busy) m_progress->begin();
    else m_progress->hide();
    m_cancel->setVisible(busy);m_cancel->setEnabled(true);
    m_status->setToolTip({});
    m_status->setText(label.isEmpty()?QStringLiteral("完全离线 · 文件不上传"):label);
    updateAppearanceActions();
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    updatePartGrabState();
    if(m_measurementPanel)m_measurementPanel->setEnabledForScene(!busy&&m_partGrabSceneReady&&bool(m_document));
    if(m_measurementAction)m_measurementAction->setEnabled(!busy&&m_partGrabSceneReady&&bool(m_document));
#endif
    updatePlacementActions();
    emit stateChanged();
}

void MainWindow::runExport(const QString& title, CadJobQueue::Work write, CadJobQueue::Completion done)
{
    // Queue cancellation can race the GUI delivery of a successful commit.
    // All file writers return normally only once the output is published.
    const auto committed=std::make_shared<bool>(false);
    runTask(title,[write=std::move(write),committed](std::atomic_bool& cancel,const ProgressCallback& progress) {
        write(cancel,progress);
        *committed=true;
    },[this,committed,done=std::move(done)](const QString& error) {
        if (*committed) {
            m_progress->complete();
            done({});
        } else if (error.contains(QStringLiteral("取消"))) {
            m_status->setText(QStringLiteral("已取消导出"));
        } else {
            m_status->setText(QStringLiteral("导出失败"));
            done(error);
        }
    });
}

void MainWindow::runTask(const QString& title,std::function<void(std::atomic_bool&,const ProgressCallback&)> work,std::function<void(const QString&)> done)
{
    if(m_jobs){
        if(m_taskPending||m_closePending)return;
        m_taskPending=true;setBusy(true,title);
        QPointer<MainWindow> self(this);
        m_cancelFlag=m_jobs->enqueue(m_owner,std::move(work),[self](int percent,const QString& stage){
            if(!self||self->m_closePending)return;
            self->m_progress->report(percent);
            self->m_status->setText(stage);
            self->m_status->setToolTip(stage);
        },[self,done=std::move(done)](const QString& error){
            if(!self)return;
            self->m_taskPending=false;self->m_cancelFlag.reset();
            if(self->m_closePending){self->finishSessionClose();return;}
            self->setBusy(false);if(!error.isEmpty())self->diagnostic(error);
            done(error);
        });
        return;
    }
    if(m_worker) return;
    m_cancelFlag=std::make_shared<std::atomic_bool>(false);const auto flag=m_cancelFlag;
    auto result=std::make_shared<QString>();
    const ProgressCallback progress=[this,flag](int percent,const QString& stage){
        QMetaObject::invokeMethod(this,[this,flag,percent,stage]{
            if (flag->load() || flag!=m_cancelFlag || !m_worker) return;
            m_progress->report(percent);
            m_status->setText(stage);
            m_status->setToolTip(stage);
        },Qt::QueuedConnection);
    };
    m_worker=QThread::create([work,flag,progress,result]{
        try {work(*flag,progress);}
        catch(const Standard_Failure& e){*result=QString::fromUtf8(e.GetMessageString());}
        catch(const std::exception& e){*result=QString::fromUtf8(e.what());}
        catch(...){*result=QStringLiteral("发生未识别的 CAD 错误。");}
    });
    connect(m_worker,&QThread::finished,this,[this,result,done]{
        auto finished=m_worker;m_worker=nullptr;finished->deleteLater();setBusy(false);
        if(!result->isEmpty()) diagnostic(*result);
        done(*result);
        if(m_closePending) close();
    });
    setBusy(true,title);m_worker->start();
}

void MainWindow::chooseFile()
{
    if(m_embedded){
        const auto paths=QFileDialog::getOpenFileNames(this,QStringLiteral("打开 STEP 文件"),{},QStringLiteral("STEP 文件 (*.stp *.step *.STP *.STEP)"));
        if(!paths.isEmpty())emit openFilesRequested(paths);return;
    }
    auto path=QFileDialog::getOpenFileName(this,QStringLiteral("打开 STEP 文件"),{},QStringLiteral("STEP 文件 (*.stp *.step *.STP *.STEP)"));
    if(!path.isEmpty()) openStep(path);
}

void MainWindow::openStep(const QString& path)
{
    if(m_embedded){emit openFilesRequested({path});return;}
    beginLoadDocument(path);
}

void MainWindow::beginLoadDocument(const QString& path)
{
    if(m_closePending)return;
    if(m_busy||m_worker) return;
    if(!isStep(path)){QMessageBox::warning(this,QStringLiteral("格式不支持"),QStringLiteral("请选择 .stp 或 .step 文件。"));return;}
    if(!confirmPlacementClose())return;
    m_placementSceneReady=false;updatePlacementActions();
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    if(m_measurementPanel)m_measurementPanel->setDocument(nullptr);
    if(m_measurementAction)m_measurementAction->setChecked(false);
    m_partGrabSceneReady=false;m_view->setGrabMode(false);updatePartGrabState();
#endif
    clearAppearanceForNewDocument();
    m_sessionPath=path;m_importFailure->hide();
    m_bomPageAction->setChecked(false);
    m_loadTimer.start();diagnostic(QStringLiteral("打开：%1").arg(path));
    auto document=std::make_shared<std::shared_ptr<CadDocument>>();auto pmi=std::make_shared<PmiCatalog>();
    const int quality=m_view->meshQuality();
    runTask(QStringLiteral("读取 STEP…"),[path,document,pmi,quality](std::atomic_bool& cancel,const ProgressCallback& progress){
        *document=loadStep(path,progress,cancel);
        if(cancel.load())throw std::runtime_error("已取消导入");
        progress(94,QStringLiteral("读取尺寸、基准与公差标注…"));*pmi=buildPmiCatalog(**document);
        (*document)->diagnostics.append(pmi->diagnostics);
        if(cancel.load())throw std::runtime_error("已取消导入");
        prepareDisplayMeshes(**document,quality,cancel,[&progress](int percent,const QString& stage){progress(95+percent*4/100,stage);});
    },[this,document,pmi](const QString& error){
        if(!error.isEmpty()) {
            if(!m_smokeDirectory.isEmpty()){QTimer::singleShot(0,qApp,[]{qApp->exit(2);});return;}
            if(m_embedded){m_importError->setText(QStringLiteral("读取未完成：%1").arg(error));m_importFailure->show();emit stateChanged();return;}
            if(!error.contains(QStringLiteral("取消")))QMessageBox::warning(this,QStringLiteral("导入未完成"),error);return;
        }
        m_colors.clear();m_savedColors.clear();m_colorHistory.clear();
        m_drawingCache.clear();
        m_document=*document;m_pmi=*pmi;m_transformPanel->setDocument(m_document);populateDocument();
        setBusy(true,QStringLiteral("建立三维显示…"));m_progress->setValue(98);m_view->setDocument(m_document,m_pmi,true);
    });
}

void MainWindow::populateDocument()
{
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    if(m_measurementPanel)m_measurementPanel->setDocument(m_document);
#endif
    m_currentSelection.clear();
    m_syncing=true; m_tree->clear();m_treeItems.clear();m_scope->clear();m_scope->addItem(QStringLiteral("总装"),-1);
    for(size_t i=0;i<m_document->occurrences.size();++i){
        const auto& occurrence=m_document->occurrences[i];auto item=new QTreeWidgetItem;
        item->setText(0,occurrence.name);item->setText(1,occurrence.partIndex>=0?QStringLiteral("零件"):QStringLiteral("装配"));item->setToolTip(0,occurrence.path);
        item->setData(0,Qt::UserRole,int(i));item->setFlags(item->flags()|Qt::ItemIsUserCheckable|Qt::ItemIsAutoTristate);item->setCheckState(0,Qt::Checked);
        if(occurrence.parent>=0&&size_t(occurrence.parent)<m_treeItems.size())m_treeItems[size_t(occurrence.parent)]->addChild(item);else m_tree->addTopLevelItem(item);
        m_treeItems.push_back(item);if(occurrence.partIndex<0)m_scope->addItem(occurrence.path,int(i));
    }
    m_tree->expandToDepth(1);m_explode->setValue(0);m_transparency->setValue(0);m_sectionPanel->reset();
    const auto quantities=partQuantities(*m_document);m_bom->setRowCount(int(m_document->parts.size()));
    int instanceCount=0;
    for(int quantity:quantities)instanceCount+=quantity;
    refreshBom();
    m_summary->setText(QStringLiteral("%1   ·   %2 种零件 / %3 个实例   ·   原单位：%4   ·   几何显示单位：mm").arg(QFileInfo(m_document->sourcePath).fileName()).arg(m_document->parts.size()).arg(instanceCount).arg(m_document->sourceUnits));
    setWindowTitle(QFileInfo(m_document->sourcePath).fileName()+QStringLiteral(" — STP Viewer"));
    m_pmiTable->setRowCount(int(m_pmi.records.size()));int renderable=0;
    for(size_t i=0;i<m_pmi.records.size();++i){const auto& record=m_pmi.records[i];
        cell(m_pmiTable,int(i),0,record.name.isEmpty()?pmiKindText(record.kind):record.name);cell(m_pmiTable,int(i),1,pmiStatusText(record.status));
        cell(m_pmiTable,int(i),2,record.semanticText+"\n"+record.reason);
        if(record.status==PmiStatus::SourceGraphics||record.status==PmiStatus::SemanticFallback)++renderable;
    }
    m_pmiSummary->setText(QStringLiteral("识别 %1 项，具备显示数据 %2 项。\n源文件标注完整性未确认；双击查看语义和诊断。").arg(m_pmi.records.size()).arg(renderable));
    m_pmiTable->resizeColumnsToContents();m_pmiTable->setColumnWidth(0,110);m_pmiTable->setColumnWidth(1,120);
    for(const auto& message:m_document->diagnostics)diagnostic(message);
    m_syncing=false;m_currentSelection.clear();showProperties({});
}

std::vector<int> MainWindow::treeSelection() const
{std::vector<int> output;for(auto item:m_tree->selectedItems())output.push_back(item->data(0,Qt::UserRole).toInt());return output;}

void MainWindow::selectionChanged(const std::vector<int>& indices,bool updateScene)
{
    if(!m_document||m_syncing)return;m_syncing=true;m_currentSelection=indices;
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    if(m_measurementPanel)m_measurementPanel->setTreeSelection(indices);
#endif
    if(updateScene)m_view->selectOccurrences(indices);
    m_tree->clearSelection();m_bom->clearSelection();
    auto parts=selectedPartIndices(*m_document,indices);
    // Empty selection means nothing in the UI; export's empty list separately means all.
    if(!indices.empty()){
        for(int index:indices)if(index>=0&&size_t(index)<m_treeItems.size())m_treeItems[size_t(index)]->setSelected(true);
        for(int part:parts){
            const auto found=std::find(m_bomPartIndices.begin(),m_bomPartIndices.end(),part);
            if(found==m_bomPartIndices.end())continue;const int row=int(found-m_bomPartIndices.begin());
            const auto index=m_bom->model()->index(row,0);m_bom->selectionModel()->select(index,QItemSelectionModel::Select|QItemSelectionModel::Rows);
        }
    }
    showProperties(indices);m_transformPanel->setSelection(indices.size()==1?indices.front():-1);m_syncing=false;updateColorActions();
}

void MainWindow::showProperties(const std::vector<int>& indices)
{
    QSignalBlocker block(m_properties);
    m_properties->setRowCount(0);auto add=[this](const QString& key,const QString& value,const QString& source){const int row=m_properties->rowCount();m_properties->insertRow(row);cell(m_properties,row,0,key);cell(m_properties,row,1,value);cell(m_properties,row,2,source);};
    if(!m_document)return;
    if(indices.empty()){add(QStringLiteral("文件"),QFileInfo(m_document->sourcePath).fileName(),QStringLiteral("文件"));add(QStringLiteral("零件定义"),QString::number(m_document->parts.size()),QStringLiteral("装配结构"));add(QStringLiteral("说明"),QStringLiteral("选择零件查看属性；包围盒不是工程标注尺寸。"),QStringLiteral("提示"));return;}
    const int index=indices.front();if(index<0||size_t(index)>=m_document->occurrences.size())return;
    const auto& occurrence=m_document->occurrences[size_t(index)];
    add(QStringLiteral("名称"),occurrence.name,QStringLiteral("文件/回退名称"));add(QStringLiteral("路径"),occurrence.path,QStringLiteral("装配结构"));
    const auto position=occurrence.worldTransform.TranslationPart();add(QStringLiteral("位置 mm"),QStringLiteral("%1, %2, %3").arg(number(position.X()),number(position.Y()),number(position.Z())),QStringLiteral("装配变换"));
    if(occurrence.partIndex<0){add(QStringLiteral("直接子项"),QString::number(occurrence.children.size()),QStringLiteral("装配结构"));return;}
    const auto& part=m_document->parts[size_t(occurrence.partIndex)];
    add(QStringLiteral("编号"),part.number.isEmpty()?QStringLiteral("文件未提供"):part.number,QStringLiteral("文件"));
    const auto material=effectiveMaterial(part);const auto density=effectiveDensity(part);
    const auto materialSource=part.manualMaterial?QStringLiteral("人工输入"):materialEditable(part)?QStringLiteral("未提供·可填写"):QStringLiteral("文件");
    const auto densitySource=part.manualDensityKgM3?QStringLiteral("人工输入"):densityEditable(part)?QStringLiteral("未提供·可填写"):QStringLiteral("文件/单位换算");
    add(QStringLiteral("材料"),material.isEmpty()?QStringLiteral("双击填写"):material,materialSource);
    editableField(m_properties->item(m_properties->rowCount()-1,1),occurrence.partIndex,1,material,materialEditable(part),materialSource);
    add(QStringLiteral("密度 kg/m³"),density?number(*density):QStringLiteral("双击填写"),densitySource);
    editableField(m_properties->item(m_properties->rowCount()-1,1),occurrence.partIndex,2,density?number(*density):QString(),densityEditable(part),densitySource);
    add(QStringLiteral("包围盒 mm"),part.bboxValid?QStringLiteral("X %1 × Y %2 × Z %3").arg(number(part.bboxMm[0]),number(part.bboxMm[1]),number(part.bboxMm[2])):QStringLiteral("不可计算"),QStringLiteral("几何计算·局部轴"));
    add(QStringLiteral("体积 mm³"),optionalNumber(part.volumeMm3),QStringLiteral("几何计算"));add(QStringLiteral("表面积 mm²"),optionalNumber(part.areaMm2),QStringLiteral("几何计算"));
    add(QStringLiteral("质量 kg"),optionalNumber(effectiveMass(part)),part.manualDensityKgM3?QStringLiteral("体积 × 人工密度"):QStringLiteral("体积 × 文件密度"));
    add(QStringLiteral("选中项数"),QString::number(indices.size()),QStringLiteral("当前选择"));
}

void MainWindow::saveBom()
{
    if(!prepareDialogWindow([this]{saveBom();}))return;
    emit viewportPanelsRequested();
    if(!m_document||m_busy)return;
    commitManualEditor();
    if(checkedLeafOccurrences().empty())return;
    QString path=QFileDialog::getSaveFileName(this,QStringLiteral("导出 Excel BOM"),QFileInfo(m_document->sourcePath).completeBaseName()+"_BOM.xlsx",QStringLiteral("Excel 工作簿 (*.xlsx)"));
    if(path.isEmpty())return;if(!path.endsWith(".xlsx",Qt::CaseInsensitive))path+=".xlsx";
    const auto document=processingDocument();
    runExport(QStringLiteral("导出 Excel BOM…"),[document,path](std::atomic_bool& cancel,const ProgressCallback& progress){
        exportBom(*document,path,&cancel,progress);
    },[this,path](const QString& error){
        if(error.isEmpty()) {
            m_status->setText(QStringLiteral("已导出 %1").arg(path));
            QMessageBox::information(this,QStringLiteral("导出完成"),path);
        } else QMessageBox::warning(this,QStringLiteral("导出失败"),error);
    });
}

void MainWindow::updateColorActions()
{
    if(!m_colorAction)return;
    const bool ready=canChangeAppearance()&&m_placementSceneReady;
    const bool face=m_view->faceColorPicking();
    const auto& faces=m_view->selectedColorFaces();const auto selected=m_view->selectedOccurrences();
    m_colorAction->setText(face?QStringLiteral("面颜色…"):QStringLiteral("零件颜色…"));
    m_colorAction->setEnabled(ready&&(face?!faces.empty():!selected.empty()));
    m_restoreColorAction->setText(face?QStringLiteral("恢复选中面底色"):QStringLiteral("恢复选中零件原色"));
    m_restoreColorAction->setEnabled(ready&&(face?
        std::any_of(faces.begin(),faces.end(),[this](const FaceColorKey& f){return m_colors.faces.count(f)>0;}):
        std::any_of(selected.begin(),selected.end(),[this](int i){return m_colors.count(i)>0||std::any_of(m_colors.faces.begin(),m_colors.faces.end(),[i](const auto& f){return f.first.occurrence==i;});})));
    if(m_fullscreenButton)m_fullscreenButton->setEnabled(ready);
    if(m_colorMode)m_colorMode->setEnabled(ready);
    if(m_randomColorAction)m_randomColorAction->setEnabled(ready);
    if(m_restoreAllColorsAction)m_restoreAllColorsAction->setEnabled(ready&&!m_colors.empty());
    m_undoColorAction->setEnabled(ready&&m_colorHistory.canUndo());m_redoColorAction->setEnabled(ready&&m_colorHistory.canRedo());
}
void MainWindow::commitColors(const ColorEdits& next,const QString& text)
{
    if(next==m_colors)return;
    m_transformPanel->cancelPreview();m_view->cancelSectionPlanePick();
    m_colorHistory.push(new ColorCommand(m_colors,next,text,[this](const ColorEdits& colors){
        m_colors=colors;m_view->setColorEdits(colors);updateColorActions();
        setWindowModified(hasPlacementChanges());emit stateChanged();
    }));
}
bool MainWindow::setPartColors(const std::vector<int>& indices,const QColor& color)
{
    if(!canChangeAppearance()||!m_placementSceneReady||!color.isValid()||indices.empty())return false;
    auto next=m_colors;QColor opaque=color.toRgb();opaque.setAlpha(255);
    for(int i:indices){if(i<0||size_t(i)>=m_document->occurrences.size()||m_document->occurrences[size_t(i)].partIndex<0)return false;next[i]=opaque;}
    commitColors(next,QStringLiteral("设置零件颜色"));return true;
}
bool MainWindow::restorePartColors(const std::vector<int>& indices)
{
    if(!canChangeAppearance()||!m_placementSceneReady)return false;
    auto next=m_colors;for(int i:indices){next.erase(i);for(auto it=next.faces.begin();it!=next.faces.end();)if(it->first.occurrence==i)it=next.faces.erase(it);else ++it;}
    commitColors(next,QStringLiteral("恢复零件原色"));return true;
}
bool MainWindow::setFaceColors(const std::vector<FaceColorKey>& faces,const QColor& color)
{
    if(!canChangeAppearance()||!m_placementSceneReady||!color.isValid()||faces.empty())return false;
    auto next=m_colors;auto opaque=color.toRgb();opaque.setAlpha(255);
    for(const auto& key:faces){if(colorFace(*m_document,key).IsNull())return false;next.faces[key]=opaque;}
    commitColors(next,QStringLiteral("设置面颜色"));return true;
}
bool MainWindow::restoreFaceColors(const std::vector<FaceColorKey>& faces)
{
    if(!canChangeAppearance()||!m_placementSceneReady)return false;
    auto next=m_colors;for(const auto& key:faces)next.faces.erase(key);commitColors(next,QStringLiteral("恢复面底色"));return true;
}
bool MainWindow::randomizeColors(quint32 seed)
{
    if(!canChangeAppearance()||!m_placementSceneReady)return false;
    emit viewportPanelsRequested();
    try {commitColors(randomColorsByName(*m_document,m_transformPanel->committedEdits(),seed),QStringLiteral("全局随机着色"));return true;}
    catch(const Standard_Failure& e){diagnostic(QString::fromUtf8(e.GetMessageString()));return false;}
    catch(const std::exception& e){diagnostic(QString::fromUtf8(e.what()));return false;}
}
bool MainWindow::prepareDialogWindow(const std::function<void()>& retry)
{
    emit viewportPanelsRequested();
    if(window()->property("viewportFullscreenTransitioning").toBool()){
        QTimer::singleShot(50,this,[this,retry]{if(!m_closePending)retry();});
        return false;
    }
    return true;
}
void MainWindow::choosePartColor()
{
    if(!prepareDialogWindow([this]{choosePartColor();}))return;
    if(!canChangeAppearance())return;
    emit viewportPanelsRequested();
    const auto document=m_document;const bool face=m_view->faceColorPicking();
    const auto faces=m_view->selectedColorFaces();const auto indices=m_view->selectedOccurrences();
    if(face?faces.empty():indices.empty())return;
    QColor initial=face?m_colors.faces.count(faces.front())?m_colors.faces.at(faces.front()):m_view->occurrenceColor(faces.front().occurrence):m_view->occurrenceColor(indices.front());
    const auto color=QColorDialog::getColor(initial,this,face?QStringLiteral("设置选中面颜色"):QStringLiteral("设置选中零件颜色"));
    if(document!=m_document||!canChangeAppearance()||!color.isValid())return;
    if(face)setFaceColors(faces,color);else setPartColors(indices,color);
}

bool MainWindow::hasPlacementChanges() const {return (m_transformPanel&&m_transformPanel->isModified())||m_colors!=m_savedColors;}

void MainWindow::updatePlacementActions()
{
    const bool ready=m_document&&m_placementSceneReady&&!m_busy&&!m_closePending;
    m_transformAction->setEnabled(ready);m_saveAssemblyAction->setEnabled(ready);
    m_drawingAction->setEnabled(ready);m_htmlAction->setEnabled(ready);
    if(m_transformPanel)m_transformPanel->setSceneEnabled(ready);
    if(m_sectionPanel)m_sectionPanel->setEnabled(ready);
    if(m_sectionAction)m_sectionAction->setEnabled(ready);
    updateColorActions();
}

void MainWindow::openPlacementPanel()
{
    emit viewportPanelsRequested();
    if(!m_transformAction->isEnabled())return;
    setBomPageVisible(false);m_view->cancelSectionPlanePick();m_view->finishPartDrag();m_view->setGrabMode(false);
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    if(m_partGrabAction)m_partGrabAction->setChecked(false);
    if(m_measurementAction)m_measurementAction->setChecked(false);
#endif
    // Display-only displacements are deliberately excluded from editable placement.
    m_explode->setValue(0);m_view->resetPartPositions();
    if(auto dock=findChild<QDockWidget*>("detailsDock"))dock->show();
    if(auto tabs=findChild<QTabWidget*>("detailsTabs"))tabs->setCurrentWidget(m_transformPanel);
    m_transformPanel->setSelection(m_currentSelection.size()==1?m_currentSelection.front():-1);
}

bool MainWindow::confirmPlacementClose()
{
    if(!hasPlacementChanges()){if(m_transformPanel)m_transformPanel->cancelPreview();return true;}
    if(m_busy){QMessageBox::information(this,QStringLiteral("模型编辑尚未保存"),QStringLiteral("请等待当前任务完成后保存或关闭。"));return false;}
    const auto answer=QMessageBox::question(this,QStringLiteral("保存模型编辑"),QStringLiteral("当前文件的位置或颜色编辑尚未另存为 STEP。是否保存？"),
        QMessageBox::Save|QMessageBox::Discard|QMessageBox::Cancel,QMessageBox::Save);
    if(answer==QMessageBox::Discard)return true;
    if(answer==QMessageBox::Save)saveAssembly(true);
    return false;
}

void MainWindow::saveAssembly(bool closeAfter)
{
    if(!prepareDialogWindow([this,closeAfter]{saveAssembly(closeAfter);}))return;
    emit viewportPanelsRequested();
    if(!m_document||m_busy||!m_placementSceneReady)return;
    if(m_transformPanel->hasPreview()){
        QMessageBox::information(this,QStringLiteral("位置预览尚未应用"),QStringLiteral("请先在位置编辑页应用或取消预览，再保存。"));return;
    }
    if(!m_pmi.records.empty()&&QMessageBox::warning(this,QStringLiteral("STEP 标注范围"),
        QStringLiteral("本版本另存装配保留完整精确几何、位置和新颜色，但不导出 PMI 标注。是否继续？"),QMessageBox::Ok|QMessageBox::Cancel,QMessageBox::Cancel)!=QMessageBox::Ok)return;
    const QFileInfo source(m_document->sourcePath);
    auto path=QFileDialog::getSaveFileName(this,QStringLiteral("另存调整后的整个装配"),
        source.dir().filePath(source.completeBaseName()+QStringLiteral("_modified.stp")),QStringLiteral("STEP 文件 (*.stp *.step)"));
    if(path.isEmpty())return;if(QFileInfo(path).suffix().isEmpty())path+=".stp";
    const auto document=m_document;const auto edits=m_transformPanel->committedEdits();const auto colors=m_colors;
    runExport(QStringLiteral("保存调整后的装配…"),[document,edits,colors,path](std::atomic_bool& cancel,const ProgressCallback& progress){
        exportPlacedAssembly(*document,edits,path,progress,cancel,colors);
    },[this,path,closeAfter,colors](const QString& error){
        if(!error.isEmpty()){QMessageBox::warning(this,QStringLiteral("另存未完成"),error);return;}
        m_savedColors=colors;m_transformPanel->markSaved();setWindowModified(hasPlacementChanges());emit stateChanged();diagnostic(QStringLiteral("装配已另存：%1。包含完整几何、已应用位置和新颜色；剖切、封盖、抓手、爆炸仅影响显示，不含 PMI。原始 BOM 和拆分导出仍使用导入数据。").arg(path));
        m_status->setText(QStringLiteral("已保存：%1").arg(path));
        if(closeAfter){if(m_embedded)emit closeAfterSaveRequested();else close();}
    });
}

void MainWindow::openModelExport(bool drawing)
{
    if (!prepareDialogWindow([this, drawing]{ openModelExport(drawing); })) return;
    if (!m_document || !m_placementSceneReady || m_busy || m_closePending) return;
    commitManualEditor();
    const auto doc = m_document;
    const auto visible = m_view->displayedLeafOccurrences();
    const auto selected = treeSelection();
    const QString title = drawing ? QStringLiteral("四视图图纸") : QStringLiteral("导出交互式 HTML");

    QDialog dialog(this);
    dialog.setWindowTitle(title);
    auto layout = new QFormLayout(&dialog);
    auto range = new QComboBox(&dialog);
    range->setObjectName("modelExportScope");
    range->addItems({QStringLiteral("整个活动模型"), QStringLiteral("当前可见部分"),
                     QStringLiteral("树中选中的零件或子装配")});
    auto model = qobject_cast<QStandardItemModel*>(range->model());
    model->item(1)->setEnabled(!visible.empty());
    model->item(2)->setEnabled(!selected.empty());
    if (drawing) range->setCurrentIndex(1);
    layout->addRow(QStringLiteral("模型范围"), range);
    auto attach = new QCheckBox(QStringLiteral("附带正式图纸（PDF 和 DXF）"), &dialog);
    attach->setObjectName("attachDrawings");
    attach->setToolTip(QStringLiteral("确认标题栏和精确投影后，嵌入当前出图状态的图纸。"));
    if (!drawing) layout->addRow(attach);
    else attach->hide();
    auto buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    auto updateRange = [=] {
        buttons->button(QDialogButtonBox::Ok)->setEnabled(model->item(range->currentIndex())->isEnabled());
    };
    connect(range, &QComboBox::currentIndexChanged, &dialog, updateRange);
    updateRange();
    layout->addRow(buttons);
    if (dialog.exec() != QDialog::Accepted || m_document != doc || m_closePending) return;

    const ExportScope scopes[]{ExportScope::Whole, ExportScope::Visible, ExportScope::Selected};
    const auto scope = scopes[range->currentIndex()];
    auto scene = std::make_shared<ExportScene>(makeExportScene(doc, scope,
        scope == ExportScope::Visible ? visible : selected, m_transformPanel->committedEdits(), m_colors));
    if (scene->leaves.empty()) {
        QMessageBox::information(this, title, QStringLiteral("所选范围中没有可导出的零件。"));
        return;
    }
    auto saveHtml = [this, scene, title](std::shared_ptr<ExportScene> drawingScene,
                                        std::shared_ptr<DrawingViews> exact, DrawingOptions options) {
        if (m_closePending || m_document != scene->document) return;
        const QFileInfo source(scene->document->sourcePath);
        QFileDialog destination(this, title, source.absolutePath(), QStringLiteral("HTML 文件 (*.html)"));
        destination.setAcceptMode(QFileDialog::AcceptSave);
        destination.setDefaultSuffix(QStringLiteral("html"));
        destination.selectFile(source.completeBaseName() + ".html");
        if (destination.exec() != QDialog::Accepted || destination.selectedFiles().isEmpty()
                || m_closePending || m_document != scene->document) return;
        const auto path = destination.selectedFiles().front();
        runExport(title, [scene, path, drawingScene, exact, options](std::atomic_bool& cancel, const ProgressCallback& progress){
            if (!drawingScene) {
                writeInteractiveHtml(path, *scene, cancel, progress);
                return;
            }
            QTemporaryDir temp;
            if (!temp.isValid()) throw std::runtime_error("无法创建图纸附件临时目录");
            const HtmlAttachments files{temp.filePath("drawing.pdf"), temp.filePath("drawing.dxf")};
            QString failure;
            progress(0, QStringLiteral("准备正式图纸附件…"));
            if (!writeDrawingPdf(files.pdfPath, *drawingScene, *exact, options, &failure,&cancel,progressRange(progress,0,15)))
                throw std::runtime_error(failure.toStdString());
            if (cancel.load()) throw std::runtime_error("已取消导出");
            if (!writeDrawingDxf(files.dxfPath, *drawingScene, *exact, options, &failure,&cancel,progressRange(progress,15,30)))
                throw std::runtime_error(failure.toStdString());
            writeInteractiveHtml(path, *scene, cancel, progressRange(progress,30,100), files);
        }, [this, path, title](const QString& error){
            if (m_closePending) return;
            if (error.isEmpty()) m_status->setText(QStringLiteral("已导出 %1").arg(path));
            else if (!error.contains(QStringLiteral("取消"))) QMessageBox::warning(this, title, error);
        });
    };
    if (!drawing && !attach->isChecked()) {
        saveHtml({}, {}, {});
        return;
    }
    {
        // Drawing preparation filters construction references. Retain the complete
        // scoped scene for interactive viewing, including genuine wire parts.
        const auto key = DrawingCache::key(*scene);
        scene = std::make_shared<ExportScene>(*scene);
        const auto cached = m_drawingCache.get(key);
        auto views = std::make_shared<DrawingViews>();
        runTask(title, [scene, views, cached](std::atomic_bool& cancel, const ProgressCallback& progress){
            prepareDrawingScene(*scene, cancel);
            if (cached) *views = cached->views;
            else *views = makeFastDrawingViews(*scene, cancel, progress);
        }, [this, scene, views, key, cached, title, drawing, saveHtml](const QString& error){
            if (m_closePending || m_document != scene->document) return;
            if (!error.isEmpty()) {
                if (!error.contains(QStringLiteral("取消"))) QMessageBox::warning(this, title, error);
                return;
            }
            if (!cached) m_drawingCache.put(key, *views, false);
            std::function<void(const DrawingViews&)> remember;
            if (!cached || !cached->exact)
                remember = [this, key](const DrawingViews& exact){ m_drawingCache.put(key, exact, true); };
            std::function<void(const DrawingViews&,const DrawingOptions&)> confirm;
            if (!drawing) {
                confirm = [this, scene, saveHtml](const DrawingViews& exact, const DrawingOptions& options){
                    QTimer::singleShot(0, this, [saveHtml, scene, copy=std::make_shared<DrawingViews>(exact), options]{
                        saveHtml(scene, copy, options);
                    });
                };
            }
            showDrawingDialog(this, *scene, *views, remember, confirm);
        });
    }
}

void MainWindow::saveParts()
{
    if(!prepareDialogWindow([this]{saveParts();}))return;
    emit viewportPanelsRequested();
    if(!m_document||m_busy)return;
    commitManualEditor();
    if(checkedLeafOccurrences().empty())return;const std::vector<int> selected;
    const auto directory=QFileDialog::getExistingDirectory(this,QStringLiteral("选择导出目录（自动创建新文件夹）"));if(directory.isEmpty())return;
    const auto document=processingDocument();
    auto result=std::make_shared<ExportResult>();
    runExport(QStringLiteral("导出精确 STEP 零件…"),[document,selected,directory,result](std::atomic_bool& cancel,const ProgressCallback& progress){*result=exportParts(*document,selected,directory,progress,cancel);},
        [this,result](const QString& error){if(!error.isEmpty()){QMessageBox::warning(this,QStringLiteral("导出未完成"),error);return;}
            for(const auto& msg:result->diagnostics)diagnostic(msg);
            m_status->setText(QStringLiteral("拆分导出完成：%1 种零件，已保存到 %2").arg(result->files.size()).arg(result->directory));
            diagnostic(QStringLiteral("拆分结果目录：%1（%2 个 STEP 文件及 manifest.xlsx）").arg(result->directory).arg(result->files.size()));
            auto message=new QMessageBox(QMessageBox::Information,QStringLiteral("拆分导出完成"),
                QStringLiteral("已导出 %1 种零件：\n%2\n\n清单：%3").arg(result->files.size()).arg(result->directory,result->manifestPath),QMessageBox::Ok,this);
            message->setAttribute(Qt::WA_DeleteOnClose);message->setObjectName("splitExportComplete");
            message->setInformativeText(QStringLiteral("结果保存在所选目录内新建的 STP_parts_ 文件夹中。"));
            #ifdef Q_OS_MACOS
            const auto folderCaption=QStringLiteral("在 Finder 中打开");
#else
            const auto folderCaption=QStringLiteral("在资源管理器中打开");
#endif
            auto openResult=message->addButton(folderCaption,QMessageBox::ActionRole);
            openResult->setObjectName("openSplitExportFolder");
            connect(openResult,&QPushButton::clicked,message,[directory=result->directory]{QDesktopServices::openUrl(QUrl::fromLocalFile(directory));});
            message->open();
        });
}

void MainWindow::diagnostic(const QString& text)
{
    if(m_closePending)return;
    m_diagnostics->append(QStringLiteral("[%1] %2").arg(QDateTime::currentDateTime().toString("HH:mm:ss"),text.toHtmlEscaped()));
}
void MainWindow::updateSection(){if(m_view&&m_sectionPanel)m_view->setSectionState(m_sectionPanel->state());}
void MainWindow::filterTree(const QString& text)
{
    for(auto item:m_treeItems)item->setHidden(!text.isEmpty());
    for(auto item:m_treeItems)if(text.isEmpty()||item->text(0).contains(text,Qt::CaseInsensitive)||item->toolTip(0).contains(text,Qt::CaseInsensitive)){
        item->setHidden(false);for(auto parent=item->parent();parent;parent=parent->parent()){parent->setHidden(false);if(!text.isEmpty())parent->setExpanded(true);}
    }
}
void MainWindow::dragEnterEvent(QDragEnterEvent* event){
    if(m_embedded){
        for(const auto& url:event->mimeData()->urls())if(url.isLocalFile()&&isStep(url.toLocalFile())){event->acceptProposedAction();return;}
        return;
    }
    if(!m_busy&&event->mimeData()->hasUrls()&&event->mimeData()->urls().size()==1&&isStep(event->mimeData()->urls().front().toLocalFile()))event->acceptProposedAction();
}
void MainWindow::dropEvent(QDropEvent* event){
    if(m_embedded){QStringList paths;for(const auto& url:event->mimeData()->urls())if(url.isLocalFile()&&isStep(url.toLocalFile()))paths.append(url.toLocalFile());
        if(!paths.isEmpty()){emit openFilesRequested(paths);event->acceptProposedAction();}return;}
    if(!event->mimeData()->urls().isEmpty())openStep(event->mimeData()->urls().front().toLocalFile());
}
void MainWindow::closeEvent(QCloseEvent* event)
{
    if(!m_closePending&&!confirmPlacementClose()){event->ignore();return;}
    if(m_embedded){requestSessionClose();event->ignore();return;}
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    if(m_measurementPanel)m_measurementPanel->prepareClose();
    m_view->finishPartDrag();
#endif
    dismissAppearanceMenu();m_appearanceDragStart.reset();m_appearanceHistory.clear();
    m_closePending=true;updateAppearanceActions();
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    updatePartGrabState();
#endif
    if(m_worker){m_closePending=true;m_cancelFlag->store(true);m_status->setText(QStringLiteral("正在结束后台任务，然后关闭…"));event->ignore();return;}
    event->accept();
}
void MainWindow::runSmokeTest(const QString& input,const QString& outputDirectory)
{m_smokeDirectory=outputDirectory;QTimer::singleShot(100,this,[this,input]{openStep(input);});}

#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
bool MainWindow::runMeasurementPathSmoke()
{
    // measurement-reference.step is a vertical cylinder centered at (0, 0).
    auto* viewport = m_view->findChild<QWidget*>(QStringLiteral("cadViewport"));
    auto* operation = m_measurementPanel->findChild<QComboBox*>(QStringLiteral("measurementOperation"));
    auto* kind = m_measurementPanel->findChild<QComboBox*>(QStringLiteral("measurementKind"));
    auto* segments = m_measurementPanel->findChild<QTableWidget*>(QStringLiteral("measurementPathSegments"));
    auto* finish = m_measurementPanel->findChild<QPushButton*>(QStringLiteral("measurementCompute"));
    if (!viewport || !operation || !kind || !segments || !finish) return false;
    m_view->setPerspective(false);
    m_view->standardView(5);
    operation->setCurrentIndex(operation->findText(QStringLiteral("连续路径")));
    const auto click = [&](double x, double y) {
        int screenX = 0, screenY = 0;
        m_view->view()->Convert(x, y, 30., screenX, screenY);
        const double ratio = viewport->devicePixelRatioF();
        const QPoint pixel(qRound(screenX / ratio), qRound(screenY / ratio));
        if (!viewport->rect().contains(pixel)) return false;
        const QPoint global = viewport->mapToGlobal(pixel);
        QMouseEvent press(QEvent::MouseButtonPress, pixel, global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QMouseEvent release(QEvent::MouseButtonRelease, pixel, global, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QCoreApplication::sendEvent(viewport, &press);
        QCoreApplication::sendEvent(viewport, &release);
        return true;
    };
    const auto pickRoute = [&] {
        return click(-4., -4.) && click(4., -4.) && click(4., 4.) && segments->rowCount() == 2;
    };
    const auto applyParameters = [&](bool useFormula) {
        for (auto* dialog : m_measurementPanel->findChildren<QDialog*>(QStringLiteral("measurementHarnessDialog"))) {
            if (!dialog->isVisible()) continue;
            dialog->findChild<QComboBox*>(QStringLiteral("measurementRadiusMode"))->setCurrentIndex(useFormula ? 1 : 0);
            if (useFormula) {
                dialog->findChild<QLineEdit*>(QStringLiteral("measurementWireDiameter"))->setText(QStringLiteral("1"));
                dialog->findChild<QLineEdit*>(QStringLiteral("measurementRadiusFormula"))->setText(QStringLiteral("2*D"));
            } else {
                dialog->findChild<QLineEdit*>(QStringLiteral("measurementBendRadius"))->setText(QStringLiteral("1"));
            }
            auto* apply = dialog->findChild<QPushButton*>(QStringLiteral("measurementApplyHarness"));
            if (!apply->isEnabled()) return false;
            apply->click();
            return true;
        }
        return false;
    };

    const int initialCount = m_measurementPanel->recordCount();
    if (!pickRoute() || !finish->isEnabled()) return false;
    finish->click();
    if (m_measurementPanel->recordCount() != initialCount + 1) return false;
    const auto source = m_measurementPanel->records().back();
    if (!source.result.path || std::abs(source.result.path->polylineLength - 16.) > 0.3
            || !std::all_of(source.request.a.begin(), source.request.a.end(), [](const MeasurementEntity& point) {
                return point.selection == MeasurementSelection::PointOnGeometry && point.surfaceParameters.has_value();
            })) return false;

    kind->setCurrentIndex(kind->findData(int(MeasurementKind::HarnessLength)));
    if (!pickRoute()) return false;
    m_measurementPanel->findChild<QPushButton*>(QStringLiteral("measurementHarnessParameters"))->click();
    if (!applyParameters(true) || !finish->isEnabled()) return false;
    for (const auto& record : m_measurementPanel->records())
        m_view->setMeasurementRecordVisible(record.id, false);
    QDir().mkpath(m_smokeDirectory);
    if (!grab().save(QDir(m_smokeDirectory).filePath(QStringLiteral("measurement-path.png")))) return false;
    for (const auto& record : m_measurementPanel->records())
        m_view->setMeasurementRecordVisible(record.id, record.visible);
    finish->click();
    if (m_measurementPanel->recordCount() != initialCount + 2) return false;
    const auto rounded = m_measurementPanel->records().back();
    if (!rounded.request.harness || rounded.request.harness->radius != 2.
            || !rounded.result.path || !rounded.result.path->harnessLength) return false;

    emit m_measurementPanel->showRecordsRequested();
    auto* table = m_measurementPanel->recordsPage()->findChild<QTableWidget*>(QStringLiteral("measurementRecords"));
    table->selectRow(initialCount);
    m_measurementPanel->recordsPage()->findChild<QPushButton*>(QStringLiteral("measurementEstimateSelected"))->click();
    if (!applyParameters(false) || m_measurementPanel->recordCount() != initialCount + 3) return false;
    const auto& saved = m_measurementPanel->records().back();
    if (!saved.request.harness || saved.request.harness->radius != 1. || !saved.result.path
            || !saved.result.path->harnessLength
            || std::abs(saved.result.path->polylineLength - source.result.path->polylineLength) > 1.e-8
            || *saved.result.path->harnessLength <= *rounded.result.path->harnessLength
            || *saved.result.path->harnessLength >= source.result.path->polylineLength) return false;
    setProperty("measurementPathSmoke", QJsonObject{
        {"passed", true}, {"polylineLength", source.result.path->polylineLength},
        {"formulaEstimate", *rounded.result.path->harnessLength}, {"historyEstimate", *saved.result.path->harnessLength}});
    return true;
}
#endif

void MainWindow::startSmokeCapture(qint64 loadMs)
{
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    // Exercise the shipped panel and queue, including history accumulation,
    // before the existing portable-bundle screenshots and export checks.
    if(m_measurementPanel&&!m_measurementSmokeStarted){
        m_measurementSmokeStarted=true;
        MeasurementEntity first,second;
        bool radial=false;
        for(size_t i=0;i<m_document->occurrences.size()&&first.shape.IsNull();++i){
            if(m_document->occurrences[i].partIndex<0)continue;
            const auto part=m_view->measurementPartEntity(int(i));
            for(TopExp_Explorer edge(part.shape,TopAbs_EDGE);edge.More();edge.Next()){
                if(BRepAdaptor_Curve(TopoDS::Edge(edge.Current())).GetType()==GeomAbs_Circle){
                    first=part;first.shape=edge.Current();first.selection=MeasurementSelection::Edge;second=first;radial=true;break;
                }
            }
            if(first.shape.IsNull()){
                TopExp_Explorer vertex(part.shape,TopAbs_VERTEX),edge(part.shape,TopAbs_EDGE);
                if(vertex.More()&&edge.More()){
                    first=part;first.shape=vertex.Current();first.selection=MeasurementSelection::Vertex;
                    second=part;second.shape=edge.Current();second.selection=MeasurementSelection::Edge;
                }
            }
        }
        if(first.shape.IsNull()){diagnostic(QStringLiteral("测量自检未找到参考几何"));QTimer::singleShot(0,qApp,[]{qApp->exit(2);});return;}
        m_measurementAction->setChecked(true);
        std::vector<MeasurementRequest> checks;
        checks.push_back({radial?MeasurementKind::Radius:MeasurementKind::Point,MeasurementCoordinates::Original,{first},{}});
        checks.push_back({radial?MeasurementKind::Diameter:MeasurementKind::Length,MeasurementCoordinates::Original,{second},{}});
        if(radial){
            auto center=first;center.selection=MeasurementSelection::FeatureCenter;
            auto axis=first;axis.selection=MeasurementSelection::FeatureAxis;
            checks.push_back({MeasurementKind::Point,MeasurementCoordinates::Original,{center},{}});
            checks.push_back({MeasurementKind::Distance,MeasurementCoordinates::Original,{axis},{center}});
        }
        const bool referenceFixture=QFileInfo(m_document->sourcePath).fileName()==QStringLiteral("measurement-reference.step");
        if(referenceFixture){
            const auto part=m_view->measurementPartEntity(first.occurrence);
            const int definition=m_document->occurrences[size_t(first.occurrence)].partIndex;
            QString error;
            if(!setManualDensity(m_document->parts[size_t(definition)],QStringLiteral("1000"),&error)){
                diagnostic(error);QTimer::singleShot(0,qApp,[]{qApp->exit(2);});return;
            }
            for(auto kind:{MeasurementKind::VolumeCenter,MeasurementKind::Mass,MeasurementKind::CenterOfMass})
                checks.push_back({kind,MeasurementCoordinates::Original,{part},{}});
        }
        std::vector<double> extensionDistances;
        const int extensionStart=int(checks.size());
        const bool extensionFixture=referenceFixture || QFileInfo(m_document->sourcePath).fileName()==QStringLiteral("measurement-extension.step");
        if(extensionFixture) {
            MeasurementEntity line,plane,point;
            for(size_t i=0;i<m_document->occurrences.size();++i) {
                if(m_document->occurrences[i].partIndex<0)continue;
                const auto part=m_view->measurementPartEntity(int(i));
                if(line.shape.IsNull()) for(TopExp_Explorer edge(part.shape,TopAbs_EDGE);edge.More();edge.Next())
                    if(BRepAdaptor_Curve(TopoDS::Edge(edge.Current())).GetType()==GeomAbs_Line) {
                        line=part;line.shape=edge.Current();line.selection=MeasurementSelection::Edge;line.extent=MeasurementExtent::Infinite;break;
                    }
                if(plane.shape.IsNull()) for(TopExp_Explorer face(part.shape,TopAbs_FACE);face.More();face.Next())
                    if(BRepAdaptor_Surface(TopoDS::Face(face.Current())).GetType()==GeomAbs_Plane) {
                        plane=part;plane.shape=face.Current();plane.selection=MeasurementSelection::Face;plane.extent=MeasurementExtent::Infinite;break;
                    }
            }
            const auto lineReference=measurementReference(line,MeasurementCoordinates::Original);
            const auto planeReference=measurementReference(plane,MeasurementCoordinates::Original);
            if(!lineReference || !planeReference) {diagnostic(QStringLiteral("无限拓展自检缺少参考线或面"));qApp->exit(2);return;}
            double farthest=-1.;gp_Pnt worldPoint;
            for(size_t i=0;i<m_document->occurrences.size();++i) {
                if(m_document->occurrences[i].partIndex<0)continue;
                const auto part=m_view->measurementPartEntity(int(i));
                for(TopExp_Explorer vertex(part.shape,TopAbs_VERTEX);vertex.More();vertex.Next()) {
                    const auto sample=BRep_Tool::Pnt(TopoDS::Vertex(vertex.Current())).Transformed(part.originalTransform);
                    const double distance=planeReference->plane->Distance(sample);
                    if(distance>farthest) {farthest=distance;worldPoint=sample;point=part;point.shape=vertex.Current();point.selection=MeasurementSelection::Vertex;}
                }
            }
            checks.push_back({MeasurementKind::Distance,MeasurementCoordinates::Original,{line},{point}});
            checks.push_back({MeasurementKind::Distance,MeasurementCoordinates::Original,{plane},{point}});
            checks.push_back({MeasurementKind::Distance,MeasurementCoordinates::Original,{line},{plane}});
            extensionDistances={lineReference->line->Distance(worldPoint),planeReference->plane->Distance(worldPoint),
                lineReference->line->Direction().Dot(planeReference->plane->Axis().Direction())==0.
                    ?planeReference->plane->Distance(lineReference->line->Location()):0.};
        }
        setProperty("measurementExtensionSmoke",extensionFixture && extensionDistances.size()==3);
        setProperty("measurementCentersSmoke",referenceFixture);
        setProperty("measurementSmokeExpected",int(checks.size()));
        setProperty("measurementReferenceSmoke",radial);
        auto stage=std::make_shared<int>(0);
        auto connection=std::make_shared<QMetaObject::Connection>();
        auto timeout=new QTimer(this);timeout->setSingleShot(true);
        connect(timeout,&QTimer::timeout,this,[this,connection]{
            QObject::disconnect(*connection);diagnostic(QStringLiteral("测量面板自检未完成"));qApp->exit(2);
        });
        const auto launch=[this](const MeasurementRequest& request){
            auto operation=m_measurementPanel->findChild<QComboBox*>(QStringLiteral("measurementOperation"));
            operation->setCurrentIndex(request.b.empty()?0:1);
            auto types=m_measurementPanel->findChild<QComboBox*>(QStringLiteral("measurementKind"));
            types->setCurrentIndex(types->findData(int(request.kind)));
            for(int slot=0;slot<(request.b.empty()?1:2);++slot){
                const auto& entity=slot==0?request.a.front():request.b.front();
                auto selection=m_measurementPanel->findChild<QComboBox*>(slot==0?QStringLiteral("measurementSelectionA"):QStringLiteral("measurementSelectionB"));
                selection->setCurrentIndex(selection->findData(int(entity.selection)));
                m_view->measurementEntityPicked(entity,slot);
                auto extent=m_measurementPanel->findChild<QCheckBox*>(slot==0?QStringLiteral("measurementExtentA"):QStringLiteral("measurementExtentB"));
                extent->setChecked(entity.extent==MeasurementExtent::Infinite);
            }
            m_measurementPanel->findChild<QPushButton*>(QStringLiteral("measurementCompute"))->click();
        };
        *connection=connect(m_measurementPanel,&MeasurementPanel::recordsChanged,this,
            [this,loadMs,stage,connection,timeout,launch,checks,extensionStart,extensionDistances]{
                if(m_measurementPanel->recordCount()!=*stage+1)return;
                if(*stage>=extensionStart && !extensionDistances.empty()) {
                    const auto& actual=m_measurementPanel->records().back();
                    const auto& expected=checks[size_t(*stage)];
                    if(actual.request.a.front().extent!=expected.a.front().extent || actual.request.b.front().extent!=expected.b.front().extent
                        || std::abs(actual.result.values.front().value-extensionDistances[size_t(*stage-extensionStart)])>1.e-6) {
                        diagnostic(QStringLiteral("打包应用无限拓展实际计算或快照错误"));qApp->exit(2);return;
                    }
                }
                ++(*stage);
                if(*stage<int(checks.size())){launch(checks[size_t(*stage)]);return;}
                QObject::disconnect(*connection);timeout->stop();timeout->deleteLater();
                QTimer::singleShot(50,this,[this,loadMs]{
                    if (property("measurementCentersSmoke").toBool() && !runMeasurementPathSmoke()) {
                        diagnostic(QStringLiteral("打包应用连续路径或线束估算自检失败"));
                        qApp->exit(2);
                        return;
                    }
                    m_measurementAction->setChecked(false);
                    startSmokeCapture(loadMs);
                });
            });
        timeout->start(30000);launch(checks.front());return;
    }
#endif
    m_bomPageAction->setChecked(false);
    QDir().mkpath(m_smokeDirectory);
    auto report=std::make_shared<QJsonObject>();
    (*report)["input"]=m_document->sourcePath;(*report)["parts"]=int(m_document->parts.size());
    (*report)["occurrences"]=int(m_document->occurrences.size());(*report)["pmiRecords"]=int(m_pmi.records.size());
    (*report)["loadMs"]=double(loadMs);(*report)["inputBytes"]=double(QFileInfo(m_document->sourcePath).size());
    (*report)["qtChineseTranslationLoaded"]=qApp->property("qtChineseTranslationLoaded").toBool();
    (*report)["qtCancelText"]=QCoreApplication::translate("QPlatformTheme","Cancel");
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    const auto pathSmoke = property("measurementPathSmoke").toJsonObject();
    const int pathRecords = pathSmoke.isEmpty() ? 0 : 3;
    const int legacyRecords = m_measurementPanel ? m_measurementPanel->recordCount() - pathRecords : 0;
    (*report)["measurementSmokePassed"]=m_measurementPanel&&legacyRecords==property("measurementSmokeExpected").toInt();
    if (!pathSmoke.isEmpty()) (*report)["measurementPathSmoke"] = pathSmoke;
    (*report)["measurementReferenceSmokePassed"]=property("measurementReferenceSmoke").toBool()
        &&(*report)["measurementSmokePassed"].toBool();
    (*report)["measurementCentersSmokePassed"]=property("measurementCentersSmoke").toBool()
        &&(*report)["measurementSmokePassed"].toBool();
    (*report)["measurementExtensionSmokePassed"]=property("measurementExtensionSmoke").toBool()
        &&(*report)["measurementSmokePassed"].toBool();
    (*report)["measurementRecordCount"]=legacyRecords;
    if(m_measurementPanel){
        QJsonArray measurements;
        QJsonArray pathMeasurements;
        for(const auto& record:m_measurementPanel->records()){
            QJsonObject measurement;measurement["id"]=QStringLiteral("M%1").arg(record.id);
            measurement["kind"]=measurementKindText(record.request.kind);
            measurement["result"]=measurementResultText(record.result,6);
            if(!record.request.a.empty())measurement["referenceA"]=measurementReferenceText(record.request.a.front());
            if(!record.request.b.empty())measurement["referenceB"]=measurementReferenceText(record.request.b.front());
            if (record.result.path) pathMeasurements.append(measurement);
            else measurements.append(measurement);
        }
        (*report)["measurements"]=measurements;
        if (!pathMeasurements.isEmpty()) (*report)["pathMeasurements"]=pathMeasurements;
    }
#endif
    const QRect available=screen()?screen()->availableGeometry():QRect();
    (*report)["layout"]=QJsonObject{{"screenAvailableLogicalWidth",available.width()},{"screenAvailableLogicalHeight",available.height()},
        {"windowLogicalWidth",width()},{"windowLogicalHeight",height()},{"viewportLogicalWidth",m_view->width()},
        {"viewportLogicalHeight",m_view->height()},{"devicePixelRatio",devicePixelRatioF()},{"compactMode",m_compactLayout}};
    auto capture=[this,report]{
        m_view->standardView(0);
        QTimer::singleShot(150,this,[this,report]{
            (*report)["screenshot"]=m_view->saveScreenshot(m_smokeDirectory+"/model.png");
            (*report)["windowScreenshot"]=grab().save(m_smokeDirectory+"/window.png");
            (*report)["bomHiddenOnModelPage"]=!m_bom->isVisible()&&!m_diagnostics->isVisible();
            m_explode->setValue(70);m_view->fitAll();
            QTimer::singleShot(150,this,[this,report]{
                (*report)["explodedScreenshot"]=m_view->saveScreenshot(m_smokeDirectory+"/exploded.png");
                m_explode->setValue(0);m_view->fitAll();
                m_sectionAxis->setCurrentIndex(1);m_transparency->setValue(35);m_pmiAction->setChecked(false);
                QTimer::singleShot(150,this,[this,report]{
                    (*report)["sectionScreenshot"]=m_view->saveScreenshot(m_smokeDirectory+"/section.png");
                    m_bomPageAction->setChecked(true);layout()->activate();
                    auto tabs=findChild<QTabWidget*>(QStringLiteral("bomPageTabs"));tabs->setCurrentIndex(0);
                    (*report)["bomPageScreenshot"]=grab().save(m_smokeDirectory+"/bom-page.png");
                    tabs->setCurrentIndex(1);
                    (*report)["diagnosticsPageScreenshot"]=grab().save(m_smokeDirectory+"/diagnostics-page.png");
                    tabs->setCurrentIndex(0);m_bomPageAction->setChecked(false);layout()->activate();
                    auto result=std::make_shared<ExportResult>();
                    const auto document=processingDocument();
                    (*report)["checkedInstancesAtExport"]=int(checkedLeafOccurrences().size());
                    // Keep modified view state active: exports must use original geometry.
                    (*report)["exportWhileViewModified"]=true;
                    const auto sample = QFileInfo(m_document->sourcePath).completeBaseName();
                    const bool testModelExports = sample == "cube" || sample == "colored-assembly" || sample == "measurement-reference";
                    const auto exportScene = testModelExports
                        ? makeExportScene(m_document, ExportScope::Whole, {}, m_transformPanel->committedEdits(), m_colors)
                        : ExportScene{};
                    runTask(QStringLiteral("运行导出自检"),[document,result,exportScene,this](std::atomic_bool& cancel,const ProgressCallback& progress){
                        exportBom(*document,m_smokeDirectory+"/BOM.xlsx");
                        *result=exportParts(*document,{},m_smokeDirectory,progress,cancel);
                        if (exportScene.document) {
                            writeModelHtml(m_smokeDirectory + "/model.html", exportScene, cancel, progress);
                            auto drawingScene = exportScene;
                            prepareDrawingScene(drawingScene, cancel);
                            const auto preview = makeFastDrawingViews(drawingScene, cancel, progress);
                            if (preview[1].visible.empty()) throw std::runtime_error("快速等轴视图为空");
                            auto views = runExactDrawingJob(QCoreApplication::applicationFilePath(),
                                                            drawingScene, cancel, progress);
                            auto options = defaultDrawingOptions(drawingScene);
                            options.title = QStringLiteral("四视图验证件");
                            options.author = QStringLiteral("设计验证");
                            options.date = QStringLiteral("2026-12-05");
                            options.number = QStringLiteral("STP-012");
                            options.revision = QStringLiteral("A");
                            QString failure;
                            if (!writeDrawingPdf(m_smokeDirectory + "/drawing.pdf", drawingScene, views, options, &failure)
                                || !writeDrawingDxf(m_smokeDirectory + "/drawing.dxf", drawingScene, views, options, &failure))
                                throw std::runtime_error(failure.toStdString());
                        }
                    },[this,report,result](const QString& error){
                        (*report)["error"]=error;(*report)["exportedFiles"]=QJsonArray::fromStringList(result->files);
                        (*report)["diagnostics"]=QJsonArray::fromStringList(m_document->diagnostics);
                        (*report)["exportDiagnostics"]=QJsonArray::fromStringList(result->diagnostics);
                        QSaveFile file(m_smokeDirectory+"/smoke-report.json");
                        const bool saved=file.open(QIODevice::WriteOnly)&&file.write(QJsonDocument(*report).toJson())>0&&file.commit();
                        bool passed=error.isEmpty()&&saved&&(*report)["screenshot"].toBool()&&(*report)["sectionScreenshot"].toBool();
                        passed=passed&&(*report)["bomHiddenOnModelPage"].toBool()&&(*report)["bomPageScreenshot"].toBool()&&(*report)["diagnosticsPageScreenshot"].toBool();
                        QTimer::singleShot(0,qApp,[passed]{qApp->exit(passed?0:2);});
                    });
                });
            });
        });
    };
    // Measure actual completed QOpenGLWidget frames while rotating the camera.
    auto viewport=m_view->findChild<QOpenGLWidget*>("cadViewport");
    if(!viewport){capture();return;}
    auto count=std::make_shared<int>(0);auto elapsed=std::make_shared<QElapsedTimer>();
    auto connection=std::make_shared<QMetaObject::Connection>();auto done=std::make_shared<bool>(false);
    auto timeout=new QTimer(this);timeout->setSingleShot(true);
    auto finish=[report,count,elapsed,connection,done,timeout,capture]{
        if(*done)return;*done=true;QObject::disconnect(*connection);timeout->stop();timeout->deleteLater();
        (*report)["rotationFrames"]=*count;(*report)["rotationMs"]=double(elapsed->elapsed());
        (*report)["rotationFps"]=*count*1000.0/std::max<qint64>(1,elapsed->elapsed());capture();
    };
    connect(timeout,&QTimer::timeout,this,finish);
    *connection=connect(viewport,&QOpenGLWidget::frameSwapped,this,[this,count,viewport,finish]{
        if(++*count>=60){finish();return;}
        const double angle=*count*0.04;
        m_view->view()->Camera()->SetDirection(gp_Dir(std::cos(angle),std::sin(angle),-0.6));
        viewport->update();
    });
    elapsed->start();timeout->start(30000);viewport->update();
}

} // namespace Stp
