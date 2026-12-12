#include "drawing_sheet.h"
#include "drawing_job.h"
#include "cad_job_queue.h"
#include "task_progress.h"
#include <QCoreApplication>
#include <QTimer>
#include "export_scene.h"
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFontMetricsF>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMouseEvent>
#include <QNativeGestureEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>
#include <utility>

namespace Stp {
namespace {
double parseScale(QString text)
{
    text=text.trimmed();
    if (text==QStringLiteral("自动")) return 0.;
    const auto fields=text.replace(QChar(0xff1a),QLatin1Char(':')).split(QLatin1Char(':'));
    if (fields.size()>2) return -1.;
    const double a=fields.front().toDouble();
    const double b=fields.size()==2 ? fields.back().toDouble() : 1.;
    if (!(a>0 && b>0)) return -1.;
    const double ratio=a/b;
    return ratio>0 && std::isfinite(ratio) ? ratio : -1.;
}

class Preview : public QWidget {
public:
    Preview() {
        setObjectName(QStringLiteral("drawingPreview"));
        setMinimumSize(430,280);
        setAccessibleName(QStringLiteral("四视图图纸预览"));
        setToolTip(QStringLiteral("滚轮缩放，放大后拖动平移，双击标题栏编辑图纸信息"));
    }
    DrawingSheet sheet;
    std::function<void()> edit;
    std::function<void(double)> zoomChanged;
    void setSheet(DrawingSheet next) {
        const bool changed = lastSize != next.size;
        sheet = std::move(next);
        lastSize = sheet.size;
        if (changed) fit();
        else update();
    }
    void fit() {
        zoom = 1.;
        focus = QPointF(.5,.5);
        dragging = false;
        unsetCursor();
        if (zoomChanged) zoomChanged(zoom);
        update();
    }
private:
    QSizeF lastSize;
    double zoom = 1.;
    // Normalised paper coordinates at viewport centre survive widget resizes.
    QPointF focus{.5,.5}, previous;
    bool dragging = false;
    QPointF viewportCenter() const { return QRectF(rect()).center(); }
    QSizeF paperSize() const {
        QSizeF size = sheet.size;
        size.scale(QSizeF(this->size())-QSizeF(16,16), Qt::KeepAspectRatio);
        return size*zoom;
    }
    QPointF boundedFocus(QPointF point) const {
        // Cover the original fitted rectangle, including on a wide window
        // where the enlarged sheet can still be narrower than the viewport.
        const double edge = .5/zoom;
        return {std::clamp(point.x(),edge,1.-edge),std::clamp(point.y(),edge,1.-edge)};
    }
    QRectF paperRect() const {
        const auto size = paperSize();
        return {viewportCenter()-QPointF(focus.x()*size.width(),focus.y()*size.height()),size};
    }
    void zoomAt(const QPointF& cursor, double factor) {
        if (!sheet.form || dragging) return;
        const double next = std::clamp(zoom*factor,1.,16.);
        if (next==zoom) return;
        const auto before = paperRect();
        const auto offset = cursor-viewportCenter();
        zoom = next;
        const auto after = paperSize();
        focus = boundedFocus({(cursor.x()-before.left())/before.width()-offset.x()/after.width(),
                              (cursor.y()-before.top())/before.height()-offset.y()/after.height()});
        setCursor(zoom>1. ? Qt::OpenHandCursor : Qt::ArrowCursor);
        if (zoomChanged) zoomChanged(zoom);
        update();
    }
protected:
    void wheelEvent(QWheelEvent* event) override {
        const double steps = event->angleDelta().y()!=0 ? event->angleDelta().y()/120. : event->pixelDelta().y()/40.;
        zoomAt(event->position(),std::pow(1.15,steps));
        event->accept();
    }
    bool event(QEvent* event) override {
        if (event->type()==QEvent::NativeGesture) {
            auto* gesture=static_cast<QNativeGestureEvent*>(event);
            if (gesture->gestureType()==Qt::ZoomNativeGesture) {
                zoomAt(gesture->position(),std::exp(gesture->value()));
                return true;
            }
        }
        return QWidget::event(event);
    }
    void mousePressEvent(QMouseEvent* event) override {
        if (zoom<=1. || !sheet.form || (event->button()!=Qt::LeftButton && event->button()!=Qt::MiddleButton)) return;
        dragging=true;
        previous=event->position();
        setCursor(Qt::ClosedHandCursor);
    }
    void mouseMoveEvent(QMouseEvent* event) override {
        if (!dragging || !sheet.form) return;
        const QPointF delta=event->position()-previous;
        previous=event->position();
        const auto paper=paperSize();
        focus=boundedFocus(focus-QPointF(delta.x()/paper.width(),delta.y()/paper.height()));
        update();
    }
    void mouseReleaseEvent(QMouseEvent* event) override {
        if (!dragging) return;
        mouseMoveEvent(event);
        dragging=false;
        setCursor(Qt::OpenHandCursor);
    }
    void paintEvent(QPaintEvent* event) override {
        QPainter painter(this);
        painter.fillRect(rect(),QColor(95,99,103));
        if (sheet.form) paintDrawingSheet(painter,sheet,paperRect(),event->rect());
    }
    void mouseDoubleClickEvent(QMouseEvent* event) override {
        if (event->button()!=Qt::LeftButton || !sheet.form || !edit) return;
        const auto r = paperRect();
        const QPointF pt = event->position()-r.topLeft();
        const double x = pt.x()*sheet.size.width()/r.width();
        const double y = pt.y()*sheet.size.height()/r.height();
        const double margin = sheet.size.width()>600 ? 20 : 10;
        if (QRectF(sheet.size.width()-margin-300,sheet.size.height()-margin-54,300,54).contains(x,y)) edit();
    }
};

void editTitle(QWidget* parent, DrawingOptions& o)
{
    QDialog editor(parent);
    editor.setWindowTitle(QStringLiteral("编辑标题栏"));
    auto* form = new QFormLayout(&editor);
    struct Field { QString label; QLineEdit* edit; double width; };
    QVector<Field> fields;
    auto field = [&](const QString& label, const QString& value, double width) {
        auto* line = new QLineEdit(value,&editor);
        line->setMinimumWidth(240);
        form->addRow(label,line);
        fields << Field{label,line,width};
        return line;
    };
    const auto* title = field(QStringLiteral("文件名称"),o.title,50);
    const auto* number = field(QStringLiteral("图号"),o.number,50);
    const auto* revision = field(QStringLiteral("图纸版本"),o.revision,25);
    const auto* author = field(QStringLiteral("作者"),o.author,12.5);
    const auto* date = field(QStringLiteral("日期"),o.date,25);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel,&editor);
    QObject::connect(buttons,&QDialogButtonBox::accepted,&editor,[&] {
        QFont font=editor.font();
        font.setPixelSize(100);
        const QFontMetricsF metrics(font);
        for (const auto& f:fields) {
            const double width=metrics.horizontalAdvance(f.edit->text());
            if (width>0 && (f.width-1.2)*metrics.capHeight()/width<1.5) {
                const auto choice=QMessageBox::question(&editor,QStringLiteral("标题栏文字过长"),
                    QStringLiteral("“%1”在标题栏内的字高将小于 1.5 毫米。保留完整文字并缩小显示？").arg(f.label),
                    QMessageBox::Yes|QMessageBox::No,QMessageBox::No);
                if (choice!=QMessageBox::Yes) { f.edit->setFocus(); return; }
            }
        }
        editor.accept();
    });
    QObject::connect(buttons,&QDialogButtonBox::rejected,&editor,&QDialog::reject);
    form->addRow(buttons);
    if (editor.exec()!=QDialog::Accepted) return;
    o.title=title->text(); o.number=number->text(); o.revision=revision->text();
    o.author=author->text(); o.date=date->text();
}
}

void showDrawingDialog(QWidget* parent, const ExportScene& scene, const DrawingViews& initialViews,
                       std::function<void(const DrawingViews&)> rememberExact,
                       const std::function<void(const DrawingViews&, const DrawingOptions&)>& attach)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(QStringLiteral("四视图图纸"));
    dialog.resize(1040,760);
    auto options = defaultDrawingOptions(scene);
    auto views = initialViews;
    bool exact = !rememberExact;
    struct PendingExport { QString path; bool pdf; DrawingOptions options; };
    std::optional<PendingExport> pending;
    bool writing=false;
    int writeStart=0;
    QString exactError;
    auto* layout = new QVBoxLayout(&dialog);
    auto* settings = new QHBoxLayout;
    auto* paper = new QComboBox(&dialog);
    paper->setObjectName("drawingPaper");
    paper->setAccessibleName(QStringLiteral("图纸幅面"));
    paper->addItem(QStringLiteral("自动"),-1);
    for (int i=0; i<4; ++i) paper->addItem(QStringLiteral("A%1").arg(i),i);
    paper->setCurrentIndex(paper->findData(options.paper));
    paper->setToolTip(QStringLiteral("自动从 A3 起逐级增大幅面，优先使正投影最大跨度达到 120 mm。"));
    auto* scale = new QComboBox(&dialog);
    scale->setObjectName("drawingScale");
    scale->setAccessibleName(QStringLiteral("图纸比例"));
    scale->setEditable(true);
    scale->setInsertPolicy(QComboBox::NoInsert);
    scale->setCompleter(nullptr);
    scale->lineEdit()->setObjectName("drawingScaleInput");
    scale->setMinimumContentsLength(9);
    scale->addItem(QStringLiteral("自动"),0.);
    for (int decade=2; decade>=-4; --decade)
        for (double ratio:drawingScales(decade)) scale->addItem(drawingScaleText(ratio),ratio);
    scale->setToolTip(QStringLiteral("自动使用最大标准比例。也可输入 1:3.7 或 0.25 等倍率，四幅视图共用同一比例。"));
    auto* actual = new QLabel(&dialog);
    actual->setObjectName("drawingActualFormat");
    auto* hidden = new QCheckBox(QStringLiteral("正投影视图显示隐藏线"),&dialog);
    auto* edit = new QPushButton(QStringLiteral("编辑标题栏…"),&dialog);
    settings->addWidget(new QLabel(scene.assembly ? QStringLiteral("总成模板") : QStringLiteral("零件模板")));
    settings->addWidget(paper);
    settings->addWidget(new QLabel(QStringLiteral("比例")));
    settings->addWidget(scale);
    settings->addWidget(actual);
    settings->addWidget(hidden);
    settings->addStretch();
    settings->addWidget(edit);
    layout->addLayout(settings);
    auto* feedback = new QLabel(&dialog);
    feedback->setObjectName("drawingLayoutMessage");
    feedback->setWordWrap(true);
    layout->addWidget(feedback);
    auto* preview = new Preview;
    layout->addWidget(preview,1);
    auto* actions = new QHBoxLayout;
    const int pages = drawingPageCount(scene);
    auto* page = new QSpinBox(&dialog);
    page->setRange(1,pages);
    page->setSuffix(QStringLiteral(" / %1 页").arg(pages));
    page->setAccessibleName(QStringLiteral("预览页码"));
    actions->addWidget(page);
    auto* fit = new QPushButton(QStringLiteral("适合窗口"),&dialog);
    fit->setObjectName("fitDrawingPreview");
    fit->setAutoDefault(false);
    auto* zoom = new QLabel(QStringLiteral("100%"),&dialog);
    zoom->setObjectName("drawingZoom");
    zoom->setAccessibleName(QStringLiteral("预览缩放倍率"));
    zoom->setMinimumWidth(zoom->fontMetrics().horizontalAdvance(QStringLiteral("1600%")));
    zoom->setToolTip(QStringLiteral("仅改变预览大小，出图比例见上方"));
    actions->addWidget(fit);
    actions->addWidget(zoom);
    preview->zoomChanged=[zoom](double value){ zoom->setText(QString::number(qRound(100*value))+'%'); };
    QObject::connect(fit,&QPushButton::clicked,preview,&Preview::fit);
    auto* status = new QHBoxLayout;
    auto* stage = new QLabel(&dialog);
    stage->setObjectName("drawingProjectionStatus");
    stage->setTextFormat(Qt::PlainText);
    stage->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
    auto* progressBar = new TaskProgressBar(&dialog);
    auto* cancelJob = new QPushButton(QStringLiteral("取消"),&dialog);
    cancelJob->setObjectName("cancelDrawingTask");
    cancelJob->setAutoDefault(false);
    stage->setMinimumHeight(cancelJob->sizeHint().height());
    cancelJob->hide();
    status->addWidget(stage,3);
    status->addWidget(progressBar,4);
    status->addWidget(cancelJob);
    hidden->setEnabled(exact);
    stage->setText(exact ? QStringLiteral("精确投影") : QStringLiteral("快速预览 · 正在计算精确投影…"));
    actions->addStretch();
    auto* pdf = new QPushButton(QStringLiteral("导出 PDF…"),&dialog);
    auto* dxf = new QPushButton(QStringLiteral("导出 DXF…"),&dialog);
    auto* close = new QPushButton(QStringLiteral("关闭"),&dialog);
    actions->addWidget(pdf);
    actions->addWidget(dxf);
    QPushButton* confirm=nullptr;
    if (attach) {
        confirm=new QPushButton(QStringLiteral("确认附带图纸"),&dialog);
        confirm->setObjectName("confirmAttachDrawing");
        actions->addWidget(confirm);
    }
    actions->addWidget(close);
    layout->addLayout(actions);
    layout->addLayout(status);
    auto resolved=options;
    const auto syncControls = [&] {
        const bool editable=!pending && !writing;
        const bool canExport=editable && preview->sheet.form && exactError.isEmpty();
        paper->setEnabled(editable);
        scale->setEnabled(editable);
        edit->setEnabled(editable);
        hidden->setEnabled(editable && exact);
        pdf->setEnabled(canExport);
        dxf->setEnabled(canExport);
        if (confirm) confirm->setEnabled(canExport && exact && !options.title.trimmed().isEmpty());
    };
    const auto refresh = [&] {
        QString message;
        try {
            auto sheet=composeDrawingSheet(scene,views,options,0);
            resolved=options;
            resolved.paper=sheet.paper;
            resolved.scale=sheet.scale;
            if (page->value()>1) sheet=composeDrawingSheet(scene,views,resolved,page->value()-1);
            preview->setSheet(std::move(sheet));
            actual->setText(QStringLiteral("A%1 · %2").arg(resolved.paper).arg(drawingScaleText(resolved.scale)));
        } catch (const std::exception& ex) {
            preview->sheet={};
            actual->clear();
            message=QString::fromUtf8(ex.what());
        }
        preview->update();
        syncControls();
        if (confirm && message.isEmpty() && options.title.trimmed().isEmpty())
            message=QStringLiteral("请在标题栏填写文件名称后再附带图纸。");
        feedback->setText(message);
        feedback->setVisible(!message.isEmpty());
    };
    if (confirm) {
        QObject::connect(confirm,&QPushButton::clicked,&dialog,[&] {
            dialog.accept();
            attach(views,resolved);
        });
    }
    preview->edit = [&] {
        if (pending || writing) return;
        editTitle(&dialog,options);
        refresh();
    };
    QObject::connect(edit,&QPushButton::clicked,&dialog,preview->edit);
    QObject::connect(paper,&QComboBox::currentIndexChanged,&dialog,[&]{
        options.paper=paper->currentData().toInt();
        refresh();
    });
    QObject::connect(scale,&QComboBox::currentTextChanged,&dialog,[&](const QString& text){
        options.scale=parseScale(text);
        refresh();
    });
    QObject::connect(hidden,&QCheckBox::toggled,&dialog,[&](bool on){ options.hiddenLines=on; refresh(); });
    QObject::connect(page,&QSpinBox::valueChanged,&dialog,refresh);
    QObject::connect(close,&QPushButton::clicked,&dialog,&QDialog::accept);
    auto jobs = std::make_unique<CadJobQueue>();
    const auto updateStage = [&](int value,const QString& text) {
        progressBar->report(value);
        stage->setText(text);
        stage->setToolTip(text);
    };
    const auto beginJob = [&] {
        progressBar->begin();
        cancelJob->setText(QStringLiteral("取消"));
        cancelJob->setEnabled(true);
        cancelJob->show();
    };
    const auto write = [&](const PendingExport& job) {
        writing=true;
        syncControls();
        if (writeStart==0) beginJob();
        updateStage(writeStart,job.pdf ? QStringLiteral("准备 PDF 图纸…") : QStringLiteral("准备 DXF 图纸…"));
        // The user can turn pages or pan while the worker reads these immutable
        // projections. A completed atomic commit wins a late cancellation.
        auto committed=std::make_shared<bool>(false);
        jobs->enqueue(1,[&scene,views,job,committed](std::atomic_bool& cancel,const ProgressCallback& progress) {
            QString error;
            const auto writer=job.pdf ? writeDrawingPdf : writeDrawingDxf;
            *committed=writer(job.path,scene,views,job.options,&error,&cancel,progress);
            if (!*committed) throw std::runtime_error(error.toStdString());
        },progressRange(updateStage,writeStart,100),[&,job,committed](const QString& error) {
            writing=false;
            writeStart=0;
            cancelJob->hide();
            syncControls();
            if (*committed) {
                progressBar->complete();
                stage->setText(QStringLiteral("已导出 %1").arg(QFileInfo(job.path).fileName()));
            } else {
                progressBar->hide();
                const bool cancelled=error.contains(QStringLiteral("取消"));
                stage->setText(cancelled ? QStringLiteral("已取消导出") : QStringLiteral("导出失败"));
                if (!cancelled) QMessageBox::warning(&dialog,QStringLiteral("导出失败"),error);
            }
            stage->setToolTip(stage->text());
        });
    };
    const auto save = [&](bool asPdf) {
        const auto base = QFileInfo(scene.document->sourcePath);
        const QString suffix = asPdf ? QStringLiteral(".pdf") : QStringLiteral(".dxf");
        const QString filter = asPdf ? QStringLiteral("PDF 图纸 (*.pdf)") : QStringLiteral("DXF 图纸 (*.dxf)");
        QFileDialog picker(&dialog,QStringLiteral("导出四视图图纸"),base.absolutePath(),filter);
        picker.setAcceptMode(QFileDialog::AcceptSave);
        picker.setFileMode(QFileDialog::AnyFile);
        picker.setDefaultSuffix(suffix.mid(1));
        picker.selectFile(base.completeBaseName()+QStringLiteral("_四视图")+suffix);
        if (picker.exec()!=QDialog::Accepted || picker.selectedFiles().isEmpty()) return;
        if (!exactError.isEmpty() || !preview->sheet.form) return;
        PendingExport job{picker.selectedFiles().front(), asPdf, options};
        if (exact) write(job);
        else {
            pending = std::move(job);
            // Reserve a final range for file output, even when the user picks
            // a destination near the end of the projection phase.
            writeStart=std::clamp(progressBar->value(),80,99);
            stage->setText(QStringLiteral("已选择保存位置 · 等待精确投影"));
            syncControls();
        }
    };
    QObject::connect(pdf,&QPushButton::clicked,&dialog,[&]{ save(true); });
    QObject::connect(dxf,&QPushButton::clicked,&dialog,[&]{ save(false); });
    const auto startProjection = [&] {
        exactError.clear();
        writeStart=0;
        beginJob();
        syncControls();
        stage->setText(QStringLiteral("快速预览 · 正在计算精确投影…"));
        const auto result = std::make_shared<DrawingViews>();
        const QString program = QCoreApplication::applicationFilePath();
        jobs->enqueue(1, [&scene,result,program](std::atomic_bool& cancel, const ProgressCallback& progress) {
            *result = runExactDrawingJob(program, scene, cancel, progress);
        }, [&](int percent, const QString& text) {
            const int value=pending && percent>=0 ? percent*writeStart/100 : percent;
            updateStage(std::min(value,99),(pending ? QStringLiteral("等待导出 · ") : QStringLiteral("快速预览 · "))+text);
        }, [&, result](const QString& error) {
            auto queued=std::exchange(pending,std::nullopt);
            exactError=error;
            if (exactError.isEmpty()) {
                // A scale picked during mesh preview can be too large for the
                // exact outline. Keep that choice editable and cache valid HLR.
                try {
                    auto check=options;
                    check.scale=0.;
                    check.hiddenLines=false;
                    composeDrawingSheet(scene,*result,check,0);
                } catch (const std::exception& ex) {
                    exactError=QString::fromUtf8(ex.what());
                }
            }
            if (!exactError.isEmpty()) {
                stage->setText(QStringLiteral("精确投影未完成 · %1").arg(exactError));
                stage->setToolTip(stage->text());
                progressBar->hide();
                cancelJob->setText(QStringLiteral("重试精确投影"));
                cancelJob->setEnabled(true);
                syncControls();
                return;
            }
            views = *result;
            exact = true;
            rememberExact(views);
            stage->setText(QStringLiteral("精确投影"));
            stage->setToolTip(stage->text());
            refresh();
            if (queued && preview->sheet.form) {
                write(*queued);
            } else {
                writeStart=0;
                cancelJob->hide();
                progressBar->hide();
                if (queued) stage->setText(QStringLiteral("导出暂停 · 请调整图纸比例后重新导出"));
            }
        });
    };
    QObject::connect(cancelJob,&QPushButton::clicked,&dialog,[&] {
        if (!exactError.isEmpty()) {
            startProjection();
            return;
        }
        cancelJob->setEnabled(false);
        stage->setText(QStringLiteral("正在取消…"));
        jobs->cancelOwner(1);
    });
    if (!exact) startProjection();
    refresh();
    dialog.exec();
    // Stop and join off-process geometry work before any captured UI or scene
    // data go out of scope. Closing the dialog also discards queued exports.
    if (jobs) jobs->cancelOwner(1);
    jobs.reset();
}
} // namespace Stp
