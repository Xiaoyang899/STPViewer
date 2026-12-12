#include "drawing_sheet.h"
#include "drawing_geometry.h"
#include "drawing_projection_common.h"
#include "export_scene.h"
#include <BRepBndLib.hxx>
#include <Bnd_Box.hxx>
#include <Precision.hxx>
#include <TopExp_Explorer.hxx>
#include <TopLoc_Location.hxx>
#include <gp_Ax3.hxx>

#include <QDate>
#include <QFile>
#include <QFileInfo>
#include <QFontMetricsF>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPageLayout>
#include <QPainter>
#include <QPainterPath>
#include <QPdfWriter>
#include <QSaveFile>
#include <QScopeGuard>
#include <QTextBoundaryFinder>

#include <algorithm>
#include <cmath>
#include <limits>
#include <mutex>
#include <optional>
#include <stdexcept>

static void initDrawingResources()
{
    Q_INIT_RESOURCE(drawing_templates);
}

namespace Stp {
void DrawingWriteProgress::check() const
{
    if (cancel) Projection::checkCancel(*cancel);
}

void DrawingWriteProgress::advance(qint64 paths, const QString& stage)
{
    check();
    processed+=paths;
    const int percent=total ? int(processed*97/total) : 0;
    if (callback && percent!=lastPercent) {
        lastPercent=percent;
        callback(percent,stage);
        check();
    }
}

namespace {
constexpr int bomCapacity = 11;
constexpr std::array<std::array<int, 2>, 4> sizes {{{1189,841},{841,594},{594,420},{420,297}}};

std::shared_ptr<const DrawingTemplate> loadTemplate(int paper, bool assembly)
{
    static const auto initialized = [] { initDrawingResources(); return true; }();
    Q_UNUSED(initialized);
    static std::mutex cacheMutex;
    std::lock_guard<std::mutex> lock(cacheMutex);
    static std::array<std::shared_ptr<const DrawingTemplate>, 8> forms;
    const int index = paper + (assembly ? 4 : 0);
    if (forms[index]) return forms[index];
    QFile file(QStringLiteral(":/drawing/%1_A%2.form")
               .arg(assembly ? QStringLiteral("Product") : QStringLiteral("Part")).arg(paper));
    if (!file.open(QIODevice::ReadOnly)) throw std::runtime_error("无法读取内置图纸模板");
    auto data = QJsonDocument::fromJson(qUncompress(file.readAll())).array();
    if (data.size() != 2) throw std::runtime_error("图纸模板数据不完整");
    auto result = std::make_shared<DrawingTemplate>();
    for (int group = 0; group < 2; ++group) {
        auto& paths = group ? result->fills : result->lines;
        for (const auto& entry : data[group].toArray()) {
            const auto points = entry.toArray();
            QPolygonF path;
            for (qsizetype j = 1; j < points.size(); j += 2)
                path << QPointF(points[j-1].toDouble()/100, points[j].toDouble()/100);
            if (group) result->filledLettering.addPolygon(path);
            paths << path;
        }
    }
    forms[index] = result;
    return result;
}

void addCell(DrawingSheet& sheet, double x, double y, double w, double h,
             QString text, double height = 3)
{
    if (!text.isEmpty()) sheet.texts << SheetText{QRectF(x+.6, y+.3, w-1.2, h-.6), std::move(text), height};
}

// Split only at grapheme boundaries. Prefer a nearby word or identifier break
// when it does not make one half substantially wider than the other.
qsizetype bomLineBreak(const QString& text, const QFontMetricsF& metrics, double width)
{
    QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme,text);
    QVector<qsizetype> cuts;
    for (auto p=finder.toNextBoundary(); p>0 && p<text.size(); p=finder.toNextBoundary())
        cuts.append(p);
    if (cuts.isEmpty()) return 0;
    const auto middle=std::lower_bound(cuts.cbegin(),cuts.cend(),width/2,
        [&](qsizetype pos,double half){ return metrics.horizontalAdvance(text,pos)<half; });
    const auto start=std::max<qsizetype>(0,middle-cuts.cbegin()-5);
    const auto end=std::min<qsizetype>(cuts.size(),middle-cuts.cbegin()+5);
    qsizetype split=0;
    double best=std::numeric_limits<double>::infinity();
    for (qsizetype i=start;i<end;++i) {
        const auto pos=cuts[i];
        const auto prior=text.at(pos-1);
        const bool separator=prior.isSpace() || QStringLiteral("-_/.,，、").contains(prior);
        const double widest=std::max(metrics.horizontalAdvance(text.left(pos)),metrics.horizontalAdvance(text.mid(pos)));
        const double score=separator ? widest*.95 : widest;
        if (score<best) { best=score; split=pos; }
    }
    return split;
}

void addBomText(DrawingSheet& sheet, const QFontMetricsF& metrics, double x, double top, const QString& text)
{
    if (text.isEmpty()) return;
    constexpr double nominal=2.6;
    const QRectF cell(x+.6,top+.3,36.3,6.4);
    const double width=metrics.horizontalAdvance(text);
    const auto split=width*nominal>cell.width()*metrics.capHeight() ? bomLineBreak(text,metrics,width) : 0;
    if (!split) {
        sheet.texts.append({cell,text,nominal});
        return;
    }
    const auto first=text.left(split);
    const auto second=text.mid(split);
    const double widest=std::max(metrics.horizontalAdvance(first),metrics.horizontalAdvance(second));
    const double lineHeight=(cell.height()-.2)/2;
    const double height=std::min({nominal,lineHeight*metrics.capHeight()/metrics.height(),
        cell.width()*metrics.capHeight()/widest});
    const QRectF line(cell.left(),cell.top(),cell.width(),lineHeight);
    sheet.texts.append({line,first,height});
    sheet.texts.append({line.translated(0,lineHeight+.2),second,height});
}

struct ViewPlacement {
    std::array<QPointF,4> center; // Center of the projected geometry, excluding its label.
    double score = std::numeric_limits<double>::infinity();
};

constexpr double labelHeight = 6.;
constexpr double labelGap = 1.5;
constexpr double viewGap = 4.;

// The title extends 100 mm to the left of the assembly table. Any view
// (including its caption) can go to the left of this step or above it.
ViewPlacement fitViews(const std::array<QRectF,4>& bounds, double scale, const QRectF& frame,
                       const QRectF& title)
{
    std::array<double,4> halfWidth, above, below;
    for (int i=0; i<4; ++i) {
        halfWidth[i] = std::max(8., bounds[i].width()*scale/2);
        above[i] = bounds[i].height()*scale/2;
        below[i] = above[i]+labelGap+labelHeight;
    }
    constexpr int combinations = 1 << 4;
    ViewPlacement best;
    for (int combination=0; combination<combinations; ++combination) {
        std::array<double,4> xMin, xMax, yMin, yMax;
        bool feasible = true;
        for (int i=0; i<4; ++i) {
            const bool aboveTitle = combination & (1 << i);
            xMin[i] = frame.left()+halfWidth[i];
            xMax[i] = (aboveTitle ? frame.right() : title.left())-halfWidth[i];
            yMin[i] = frame.top()+above[i];
            yMax[i] = (aboveTitle ? title.top() : frame.bottom())-below[i];
            if (xMin[i]>xMax[i] || yMin[i]>yMax[i]) { feasible=false; break; }
        }
        if (!feasible) continue;
        // Top and front share x. Front and right share y. Each diagonal pair
        // can clear one another along either axis; enumerate both possibilities.
        for (int diagonal=0; diagonal<4; ++diagonal) {
            double isoGap = halfWidth[0]+viewGap+halfWidth[1];
            double rightGap = halfWidth[2]+viewGap+halfWidth[3];
            double topGap = below[0]+viewGap+above[2];
            double isoDown = below[1]+viewGap+above[3];
            if (diagonal&1) rightGap=std::max(rightGap,halfWidth[0]+viewGap+halfWidth[3]);
            else topGap=std::max(topGap,below[0]+viewGap+above[3]);
            if (diagonal&2) isoGap=std::max(isoGap,halfWidth[2]+viewGap+halfWidth[1]);
            else isoDown=std::max(isoDown,below[1]+viewGap+above[2]);

            const double leftMin=std::max(xMin[0],xMin[2]);
            const double leftMax=std::min({xMax[0],xMax[2],xMax[1]-isoGap,xMax[3]-rightGap});
            const double bottomMin=std::max({yMin[2],yMin[3],yMin[0]+topGap,yMin[1]+isoDown});
            const double bottomMax=std::min(yMax[2],yMax[3]);
            if (leftMin>leftMax || bottomMin>bottomMax) continue;
            const double idealLeft=frame.left()+frame.width()*.25, idealRight=frame.right()-frame.width()*.25;
            const double idealTop=frame.top()+frame.height()*.25, idealBottom=frame.bottom()-frame.height()*.25;
            const double left=std::clamp(idealLeft,leftMin,leftMax);
            const double bottom=std::clamp(idealBottom,bottomMin,bottomMax);
            const double isoX=std::clamp(idealRight,std::max(left+isoGap,xMin[1]),xMax[1]);
            const double rightX=std::clamp(idealRight,std::max(left+rightGap,xMin[3]),xMax[3]);
            const double topY=std::clamp(idealTop,yMin[0],std::min(bottom-topGap,yMax[0]));
            const double isoY=std::clamp(idealTop,yMin[1],std::min(bottom-isoDown,yMax[1]));
            const auto sq=[](double x){return x*x;};
            const double score=2*sq(left-idealLeft)+2*sq(bottom-idealBottom)+sq(isoX-idealRight)
                             +sq(rightX-idealRight)+sq(topY-idealTop)+sq(isoY-idealTop);
            if (score<best.score) {
                best.center={QPointF(left,topY),QPointF(isoX,isoY),QPointF(left,bottom),QPointF(rightX,bottom)};
                best.score=score;
            }
        }
    }
    return best;
}

// A wire seen exactly along its axis has a single projected point. Bound the
// actual trimmed curves; coincident end vertices alone can also describe a loop.
std::optional<QPointF> endOnPoint(const ExportScene& scene, size_t view)
{
    if (!scene.document) return {};
    gp_Trsf camera;
    camera.SetTransformation(gp_Ax3(Projection::frames()[view]));
    Bnd_Box box;
    bool hasEdges=false;
    for (int id : scene.leaves) {
        const auto& shape=drawingShape(scene,scene.document->occurrences.at(id).partIndex);
        if (shape.IsNull()) continue;
        if (TopExp_Explorer(shape,TopAbs_FACE).More()) return {};
        hasEdges |= TopExp_Explorer(shape,TopAbs_EDGE).More();
        BRepBndLib::AddOptimal(shape.Moved(TopLoc_Location(camera*scene.world.at(id))),box,false,false);
    }
    if (!hasEdges || box.IsVoid() || box.IsOpen()) return {};
    double x0,y0,z0,x1,y1,z1;
    box.Get(x0,y0,z0,x1,y1,z1);
    if (std::max(x1-x0,y1-y0)>4*Precision::Confusion()) return {};
    return QPointF((x0+x1)/2,-(y0+y1)/2);
}

struct ViewGeometry {
    std::array<QRectF,4> bounds;
    std::array<std::optional<QPointF>,4> endPoints;
    double orthographicSpan = 0.;
};

ViewGeometry measureViews(const ExportScene& scene, const DrawingViews& views, const std::atomic_bool* cancel)
{
    ViewGeometry geometry;
    auto& bounds = geometry.bounds;
    for (size_t i = 0; i < views.size(); ++i) {
        double x0 = std::numeric_limits<double>::max(), y0 = x0;
        double x1 = -x0, y1 = -y0;
        auto include = [&](const QVector<QPolygonF>& lines) {
            for (const auto& line : lines) {
                if (cancel) Projection::checkCancel(*cancel);
                for (const auto& point : line) {
                    x0 = std::min(x0,point.x());
                    y0 = std::min(y0,point.y());
                    x1 = std::max(x1,point.x());
                    y1 = std::max(y1,point.y());
                }
            }
        };
        include(views[i].visible);
        if (x1<x0 || (x0==x1 && y0==y1)) {
            const auto point = endOnPoint(scene,i);
            if (!point) throw std::runtime_error("视图没有可见轮廓");
            geometry.endPoints[i]=point;
            x0=x1=point->x();
            y0=y1=point->y();
        }
        if (i!=1) {
            geometry.orthographicSpan=std::max({geometry.orthographicSpan,x1-x0,y1-y0});
            // Reserve the hidden outlines as well, so toggling hidden lines
            // cannot change the paper, scale or orthographic alignment.
            include(views[i].hidden);
        }
        bounds[i]=QRectF(QPointF(x0,y0),QPointF(x1,y1));
    }
    // Align the same model coordinate in each related orthographic pair.
    const double xLeft = std::min(bounds[0].left(),bounds[2].left());
    const double xRight = std::max(bounds[0].right(),bounds[2].right());
    const double yTop = std::min(bounds[2].top(),bounds[3].top());
    const double yBottom = std::max(bounds[2].bottom(),bounds[3].bottom());
    for (int i : {0,2}) { bounds[i].setLeft(xLeft); bounds[i].setRight(xRight); }
    for (int i : {2,3}) { bounds[i].setTop(yTop); bounds[i].setBottom(yBottom); }
    return geometry;
}

struct DrawingLayout {
    int paper;
    double scale;
    ViewPlacement placement;
};

// Only a rejected custom ratio needs the continuous limit. Round towards a
// smaller drawing so the value shown in the message can be entered as-is.
QString maximumScaleText(const std::array<QRectF,4>& bounds, const QRectF& frame,
                         const QRectF& title, double upper)
{
    double low=0.;
    for (int i=0;i<55;++i) {
        const double trial=low+(upper-low)/2;
        if (std::isfinite(fitViews(bounds,trial,frame,title).score)) low=trial;
        else upper=trial;
    }
    constexpr double precision=10000.;
    const double safe=low>=1 ? std::floor(low*precision)/precision : precision/std::ceil(precision/low);
    return drawingScaleText(safe);
}

DrawingLayout selectLayout(const ViewGeometry& geometry, bool assembly, const DrawingOptions& options)
{
    const auto& bounds=geometry.bounds;
    double maxWidth=0., maxHeight=0.;
    for (const auto& b:bounds) {
        maxWidth=std::max(maxWidth,b.width());
        maxHeight=std::max(maxHeight,b.height());
    }
    if (!(maxWidth>0 || maxHeight>0)) throw std::runtime_error("投影视图尺寸无效");
    if (!std::isfinite(options.scale) || options.scale<0)
        throw std::runtime_error("请输入正数比例，例如 1:3.7、2:1 或 0.25。");

    // All four views, including labels, stay to the left of the BOM for
    // its entire column. Allow for both the view and template pen radii.
    constexpr double clearance=4.3;
    constexpr double readableSpan=120.;
    const bool autoPaper=options.paper<0;
    for (int paper=autoPaper ? 3 : options.paper; paper>=0; --paper) {
        const double margin=paper<2 ? 20 : 10;
        const double right=sizes[paper][0]-margin, bottom=sizes[paper][1]-margin;
        const QRectF frame(QPointF(margin+5,margin+5),
                           QPointF(assembly ? right-200-clearance : right-5,bottom-5));
        const QRectF title(QPointF(right-300-clearance,bottom-54-clearance),QPointF(right,bottom));
        double upper=std::numeric_limits<double>::infinity();
        if (maxWidth>0) upper=std::min(upper,frame.width()/maxWidth);
        if (maxHeight>0) upper=std::min(upper,frame.height()/maxHeight);
        if (!std::isfinite(upper) || upper<=0) throw std::runtime_error("投影视图尺寸无效");
        if (options.scale>0) {
            const auto placement=fitViews(bounds,options.scale,frame,title);
            if (std::isfinite(placement.score)) return {paper,options.scale,placement};
            if (!autoPaper || paper==0) {
                const QString message=QStringLiteral("A%1 放不下所选比例。最大可用比例约为 %2。")
                    .arg(paper).arg(maximumScaleText(bounds,frame,title,upper));
                throw std::runtime_error(message.toStdString());
            }
            continue;
        }
        // Test each real footprint directly. The first fit is the largest
        // standard ratio, even when a view falls exactly on a fit threshold.
        const int firstDecade=static_cast<int>(std::floor(std::log10(upper)));
        bool fitted=false;
        for (int exponent=firstDecade; !fitted && exponent>=std::numeric_limits<double>::min_exponent10; --exponent) {
            for (double scale:drawingScales(exponent)) {
                if (!std::isfinite(scale)) continue;
                const auto placement=fitViews(bounds,scale,frame,title);
                if (!std::isfinite(placement.score)) continue;
                if (!autoPaper || paper==0 || geometry.orthographicSpan*scale>=readableSpan)
                    return {paper,scale,placement};
                fitted=true;
                break;
            }
        }
        if (!autoPaper) break;
    }
    throw std::runtime_error("所选比例无法容纳四视图，请减小比例或选择更大的幅面。");
}

void placeViews(DrawingSheet& sheet, const DrawingViews& views, const ViewGeometry& geometry,
                const ViewPlacement& placement, bool showHidden, const std::atomic_bool* cancel)
{
    const auto& bounds=geometry.bounds;
    const auto& endPoints=geometry.endPoints;
    const double scale=sheet.scale;
    const QString titles[] = {QStringLiteral("顶视图"),QStringLiteral("等轴视图"),
                              QStringLiteral("正视图"),QStringLiteral("右侧视图")};
    for (int i = 0; i < 4; ++i) {
        const auto center=placement.center[i];
        const double width=std::max(16.,scale*bounds[i].width());
        const double height=scale*bounds[i].height();
        const double titleTop=center.y()+height/2+labelGap;
        sheet.viewAreas[i]=QRectF(center.x()-width/2,center.y()-height/2,width,height+labelGap+labelHeight);
        const auto transform = QTransform::fromTranslate(center.x(),center.y())
                               .scale(scale,scale).translate(-bounds[i].center().x(),-bounds[i].center().y());
        auto addLines=[&](const QVector<QPolygonF>& paths, DrawingLayer layer) {
            for (const auto& p:paths) {
                if (cancel) Projection::checkCancel(*cancel);
                sheet.lines.append({transform.map(p),layer});
            }
        };
        if (showHidden && i != 1) addLines(views[i].hidden,DrawingLayer::Hidden);
        if (endPoints[i]) {
            sheet.lines << SheetLine{QPolygonF{transform.map(*endPoints[i])},DrawingLayer::Visible};
        } else {
            addLines(views[i].visible,DrawingLayer::Visible);
        }
        addCell(sheet,center.x()-width/2,titleTop,width,labelHeight,titles[i],3);
    }
}
}

QVector<double> drawingScales(int decade)
{
    // GB/T 14690 tables 1 and 2, in descending order without decade duplicates.
    if (decade>=0) {
        const double unit=std::pow(10.,decade);
        return {5*unit,4*unit,2.5*unit,2*unit,unit};
    }
    const double unit=std::pow(10.,decade+1);
    return {unit/1.5,unit/2,unit/2.5,unit/3,unit/4,unit/5,unit/6,unit/10};
}

QString drawingScaleText(double scale)
{
    return scale >= 1 ? QStringLiteral("%1:1").arg(scale,0,'g',9)
                      : QStringLiteral("1:%1").arg(1/scale,0,'g',9);
}

DrawingOptions defaultDrawingOptions(const ExportScene& scene)
{
    DrawingOptions o;
    if (scene.assembly) o.paper=-1;
    o.title = QFileInfo(scene.document->sourcePath).completeBaseName();
    o.date = QDate::currentDate().toString(Qt::ISODate);
    return o;
}

int drawingPageCount(const ExportScene& scene)
{
    return scene.assembly ? std::max(1,int((scene.bom.size()+bomCapacity-1)/bomCapacity)) : 1;
}

DrawingSheet composeDrawingSheet(const ExportScene& scene, const DrawingViews& views,
                                 const DrawingOptions& o, int page, const std::atomic_bool* cancel)
{
    if (cancel) Projection::checkCancel(*cancel);
    if (o.paper< -1 || o.paper>=4 || page<0 || page>=drawingPageCount(scene))
        throw std::runtime_error("图纸幅面或页码无效");
    DrawingSheet sheet;
    if (page==0 || o.paper<0 || o.scale==0) {
        const auto geometry=measureViews(scene,views,cancel);
        const auto layout=selectLayout(geometry,scene.assembly,o);
        sheet.paper=layout.paper;
        sheet.scale=layout.scale;
        if (page==0) placeViews(sheet,views,geometry,layout.placement,o.hiddenLines,cancel);
    } else {
        // Exporters pass the already resolved first-page settings to continuations.
        sheet.paper=o.paper;
        sheet.scale=o.scale;
    }
    const auto size = sizes[sheet.paper];
    sheet.size = QSizeF(size[0],size[1]);
    sheet.form = loadTemplate(sheet.paper,scene.assembly);
    const double margin = sheet.paper<2 ? 20 : 10;
    const double right = sheet.size.width()-margin, base = sheet.size.height()-margin;
    const double reservedHeight = scene.assembly ? 147 : 54;
    const QRectF area(QPointF(margin+5,margin+5),QPointF(right-5,base-reservedHeight-4));
    auto titleCell = [&](double x,double y,double w,double h,const QString& text,double height=3.) {
        addCell(sheet,right+x,base-y-h,w,h,text,height);
    };
    titleCell(-62.5,18,12.5,9,drawingScaleText(sheet.scale),2.4);
    if (page>0)
        addCell(sheet,area.left(),area.top(),area.width(),area.height(),QStringLiteral("装配明细表（续）"),6);
    titleCell(-100,36,50,18,o.title,5);
    titleCell(-187.5,27,12.5,9,o.author,2.5);
    titleCell(-175,27,25,9,o.date,2.8);
    titleCell(-50,18,50,11,o.number,4);
    titleCell(-100,18,25,9,o.revision);
    titleCell(-100,0,50,9,QStringLiteral("第 %1 页  共 %2 页").arg(page+1).arg(drawingPageCount(scene)));
    if (scene.assembly) {
        QFont font;
        font.setPixelSize(100);
        const QFontMetricsF metrics(font);
        for (int i=0; i<bomCapacity; ++i) {
            if (cancel) Projection::checkCancel(*cancel);
            const int index = page*bomCapacity+i;
            if (index>=scene.bom.size()) break;
            const auto& row = scene.bom[index];
            const double y = 68+i*7;
            titleCell(-200,y,12.5,7,QString::number(index+1),2.6);
            addBomText(sheet,metrics,right-187.5,base-y-7,row.number);
            addBomText(sheet,metrics,right-150,base-y-7,row.name);
            titleCell(-112.5,y,25,7,QString::number(row.quantity),2.6);
            addBomText(sheet,metrics,right-87.5,base-y-7,row.material);
        }
    }
    return sheet;
}

static void renderSheet(QPainter& painter, const DrawingSheet& s, const QRectF& target,
                        const QRectF& viewport, DrawingWriteProgress* writing)
{
    if (target.isEmpty() || !s.form || s.size.isEmpty()) return;
    const auto exposed=viewport.isEmpty() ? target : target.intersected(viewport);
    if (exposed.isEmpty()) return;
    const double sx=target.width()/s.size.width(), sy=target.height()/s.size.height();
    const bool clipped=exposed!=target;
    // Convert the dirty area to sheet millimetres with a one-pixel halo for
    // antialiasing. Avoid dispatching offscreen geometry to the paint engine.
    const QRectF area((exposed.left()-target.left()-1)/sx,(exposed.top()-target.top()-1)/sy,
                      (exposed.width()+2)/sx,(exposed.height()+2)/sy);
    painter.save();
    const auto restore=qScopeGuard([&]{ painter.restore(); });
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setClipRect(exposed,Qt::IntersectClip);
    painter.fillRect(target, Qt::white);
    painter.translate(target.topLeft());
    painter.scale(sx,sy);
    painter.setPen(QPen(Qt::black,.19));
    for (const auto& p : s.form->lines) painter.drawPolyline(p);
    painter.fillPath(s.form->filledLettering,Qt::black);
    if (writing) writing->advance(s.form->lines.size()+s.form->fills.size(),QStringLiteral("写入 PDF 图框"));
    const QPen visible(Qt::black,.34,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin);
    QPen hidden(Qt::black,.18);
    hidden.setDashPattern({8.,4.});
    for (const auto& line : s.lines) {
        if (clipped && !line.inkBounds.intersects(area)) continue;
        painter.setPen(line.layer==DrawingLayer::Hidden ? hidden : visible);
        if (line.points.size()==1) painter.drawPoint(line.points.front());
        else painter.drawPolyline(line.points);
        if (writing) writing->advance(1,QStringLiteral("写入 PDF 视图"));
    }
    // Measure at a large font size so fractional millimetres remain precise on PDF and screen.
    QFont font = painter.font();
    font.setPixelSize(100);
    painter.setFont(font);
    const QFontMetricsF metrics(font);
    painter.setPen(Qt::black);
    for (const auto& item : s.texts) {
        if (clipped && !item.rect.intersects(area)) continue;
        const double width = metrics.horizontalAdvance(item.value);
        if (width<=0) continue;
        const double scale = std::min({item.height/metrics.capHeight(), item.rect.width()/width,
                                       item.rect.height()/metrics.height()});
        painter.save();
        painter.translate(item.rect.center());
        painter.scale(scale,scale);
        painter.drawText(QPointF(-width/2,(metrics.ascent()-metrics.descent())/2),item.value);
        painter.restore();
    }
}

void paintDrawingSheet(QPainter& painter, const DrawingSheet& sheet, const QRectF& target, const QRectF& viewport)
{
    renderSheet(painter,sheet,target,viewport,nullptr);
}

bool writeDrawingPdf(const QString& path, const ExportScene& scene, const DrawingViews& views,
                     const DrawingOptions& o, QString* error, std::atomic_bool* cancel, const ProgressCallback& progress)
{
    try {
        if (error) error->clear();
        DrawingWriteProgress writing{cancel,progress};
        writing.check();
        if (progress) progress(-1,QStringLiteral("准备 PDF 图纸"));
        auto sheet = composeDrawingSheet(scene,views,o,0,cancel);
        const int count=drawingPageCount(scene);
        writing.total=sheet.lines.size()+count*(sheet.form->lines.size()+sheet.form->fills.size());
        writing.advance(0,QStringLiteral("开始写入 PDF"));
        QSaveFile output(path);
        if (!output.open(QIODevice::WriteOnly)) throw std::runtime_error(output.errorString().toStdString());
        {
            QPdfWriter writer(&output);
            writer.setTitle(o.title);
            writer.setCreator(QStringLiteral("STP Viewer"));
            auto resolved=o;
            resolved.paper=sheet.paper;
            resolved.scale=sheet.scale;
            writer.setResolution(300);
            writer.setPageLayout(QPageLayout(QPageSize(sheet.size,QPageSize::Millimeter),QPageLayout::Portrait,
                                             QMarginsF(0,0,0,0),QPageLayout::Millimeter));
            QPainter painter(&writer);
            if (!painter.isActive()) throw std::runtime_error("无法初始化 PDF 绘图设备");
            for (int i=0; i<count; ++i) {
                writing.check();
                if (i) {
                    if (!writer.newPage()) throw std::runtime_error("无法写入 PDF 续页");
                    sheet = composeDrawingSheet(scene,views,resolved,i,cancel);
                }
                renderSheet(painter,sheet,QRectF(0,0,writer.width(),writer.height()),{},&writing);
            }
            writing.check();
            if (!painter.end()) throw std::runtime_error("无法结束 PDF 绘制");
        }
        if (progress) progress(99,QStringLiteral("正在保存 PDF"));
        writing.check();
        if (!output.commit()) throw std::runtime_error(output.errorString().toStdString());
        if (progress) progress(100,QStringLiteral("PDF 图纸已保存"));
        return true;
    } catch (const std::exception& ex) {
        if (error) *error = QString::fromUtf8(ex.what());
        return false;
    }
}
} // namespace Stp
