#include "drawing_sheet.h"
#include "export_scene.h"
#include <QFile>
#include <QFontMetricsF>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTextStream>

#include <algorithm>
#include <stdexcept>

namespace Stp {
namespace {
QString hexHandle(quint64 value) { return QString::number(value,16).toUpper(); }

// The fixed R2013 records carry standard viewport, plot, table and dictionary defaults.
// The sheet records reference one another by handle; entity handles follow all sheet records.
struct PageRecords {
    QMap<QString,QString> values;
    QString expand(QString record) const {
        for (auto it=values.cbegin(); it!=values.cend(); ++it) record.replace(it.key(),it.value());
        return record;
    }
};

PageRecords recordsForPage(int index, QSizeF size, int paper)
{
    const quint64 base=0x100+quint64(index)*5;
    auto n=[](double v){return QString::number(v,'g',12);};
    return {{{"@record",hexHandle(base)},{"@block",hexHandle(base+1)},{"@end",hexHandle(base+2)},
        {"@layout",hexHandle(base+3)},{"@view",hexHandle(base+4)},
        {"@sheet",QStringLiteral("Sheet%1").arg(index+1)},
        {"@space",index==0?QStringLiteral("*Paper_Space"):QStringLiteral("*Paper_Space%1").arg(index-1)},
        {"@index",QString::number(index+1)},{"@width",n(size.width())},{"@height",n(size.height())},
        {"@paper",QString::number(paper)},{"@cx",n(size.width()/2)},{"@cy",n(size.height()/2)},
        {"@vw",n(size.width()*1.1)},{"@vh",n(size.height()*1.1)}}};
}

void writePageEntities(QTextStream& out, const DrawingSheet& sheet, const QString& owner,
                       bool paperSpace, quint64& nextHandle, DrawingWriteProgress& writing)
{
    const double pageHeight=sheet.size.height();
    auto entity=[&](const QString& kind, const QString& layer) {
        out<<"0\n"<<kind<<"\n5\n"<<hexHandle(nextHandle++)<<"\n330\n"<<owner<<"\n100\nAcDbEntity\n";
        if (paperSpace) out<<"67\n1\n";
        out<<"8\n"<<layer<<"\n";
    };
    auto polyline=[&](const QPolygonF& p, const QString& layer, int weight, bool dashed) {
        if (p.size()<2) return;
        entity(QStringLiteral("LWPOLYLINE"),layer);
        if (dashed) out<<"6\nDASHED\n";
        const int count=int(p.size())-(p.isClosed()?1:0);
        out<<"370\n"<<weight<<"\n100\nAcDbPolyline\n90\n"<<count<<"\n70\n"<<(p.isClosed()?1:0)<<"\n";
        for (int i=0;i<count;++i) {
            if ((i&1023)==0) writing.check();
            out<<"10\n"<<p[i].x()<<"\n20\n"<<pageHeight-p[i].y()<<"\n";
        }
    };
    for (const auto& p: sheet.form->lines) {
        polyline(p,"FRAME",18,false);
        writing.advance(1,QStringLiteral("写入 DXF 图框"));
    }
    if (!sheet.form->fills.isEmpty()) {
        // CATIA's outlined lettering and embedded company logo have nested contours.
        // One solid hatch with normal island detection keeps their counters open.
        entity(QStringLiteral("HATCH"),QStringLiteral("FRAME"));
        out<<"100\nAcDbHatch\n10\n0\n20\n0\n30\n0\n210\n0\n220\n0\n230\n1\n2\nSOLID\n70\n1\n71\n0\n91\n"
           <<sheet.form->fills.size()<<"\n";
        for (const auto& p: sheet.form->fills) {
            const int count=int(p.size())-(p.isClosed()?1:0);
            out<<"92\n2\n72\n0\n73\n1\n93\n"<<count<<"\n";
            for(int i=0;i<count;++i) out<<"10\n"<<p[i].x()<<"\n20\n"<<pageHeight-p[i].y()<<"\n";
            out<<"97\n0\n";
            writing.advance(1,QStringLiteral("写入 DXF 图框"));
        }
        out<<"75\n0\n76\n1\n98\n0\n";
    }
    for (const auto& line:sheet.lines) {
        const bool hidden=line.layer==DrawingLayer::Hidden;
        if (line.points.size()==1) {
            const auto& p=line.points.front();
            entity(QStringLiteral("POINT"),QStringLiteral("VISIBLE"));
            out<<"370\n35\n100\nAcDbPoint\n10\n"<<p.x()<<"\n20\n"<<pageHeight-p.y()<<"\n30\n0\n";
        } else {
            polyline(line.points,hidden ? "HIDDEN":"VISIBLE",hidden?18:35,hidden);
        }
        writing.advance(1,QStringLiteral("写入 DXF 视图"));
    }
    QFont font; font.setPixelSize(100);
    const QFontMetricsF metrics(font);
    for (const auto& t:sheet.texts) {
        writing.check();
        QString value=t.value;
        value.replace(QRegularExpression(QStringLiteral("[\\x00-\\x1f\\x7f]")),QStringLiteral(" "));
        // DXF TEXT uses %% sequences and backslashes for control codes. Escape
        // literal user input without changing the displayed title or part name.
        value.replace(QStringLiteral("\\"),QStringLiteral("\\U+005C"));
        value.replace(QStringLiteral("%"),QStringLiteral("\\U+0025"));
        const double w=metrics.horizontalAdvance(t.value);
        if (w<=0) continue;
        double h=std::min({t.height,t.rect.width()*metrics.capHeight()/w,
                                t.rect.height()*metrics.capHeight()/metrics.height()});
        const auto c=t.rect.center();
        entity(QStringLiteral("TEXT"),QStringLiteral("LABEL"));
        out<<"100\nAcDbText\n10\n"<<c.x()<<"\n20\n"<<pageHeight-c.y()<<"\n30\n0\n40\n"<<h
           <<"\n1\n"<<value<<"\n7\nStandard\n72\n1\n11\n"<<c.x()<<"\n21\n"<<pageHeight-c.y()
           <<"\n31\n0\n100\nAcDbText\n73\n2\n";
    }
}
}

bool writeDrawingDxf(const QString& path,const ExportScene& scene,const DrawingViews& views,
                     const DrawingOptions& options,QString* error,std::atomic_bool* cancel,
                     const ProgressCallback& progress)
{
    try {
        if (error) error->clear();
        DrawingWriteProgress writing{cancel,progress};
        writing.check();
        if (progress) progress(-1,QStringLiteral("准备 DXF 图纸"));
        const auto first = composeDrawingSheet(scene,views,options,0,cancel);
        auto resolved=options;
        resolved.paper=first.paper;
        resolved.scale=first.scale;
        QFile skeleton(QStringLiteral(":/drawing/r2013.json"));
        if (!skeleton.open(QIODevice::ReadOnly)) throw std::runtime_error("无法读取内置 DXF 资源");
        const auto parts=QJsonDocument::fromJson(skeleton.readAll()).object();
        auto record=[&](const char* key){return parts.value(QLatin1String(key)).toString();};
        QString body=record("body");
        if (!body.contains("#Entities\n")) throw std::runtime_error("DXF 模板数据不完整");
        const int count=drawingPageCount(scene);
        writing.total=2*first.lines.size()+(count+1)*(first.form->lines.size()+first.form->fills.size());
        writing.advance(0,QStringLiteral("开始写入 DXF"));
        body.replace(QStringLiteral("@records"),QString::number(count+1));
        QSaveFile file(path);
        if (!file.open(QIODevice::WriteOnly)) throw std::runtime_error(file.errorString().toStdString());
        QTextStream out(&file);
        out.setLocale(QLocale::c());
        out.setEncoding(QStringConverter::Utf8);
        out.setRealNumberPrecision(12);
        quint64 nextHandle=0x100+quint64(count)*5;
        const auto lines=body.split('\n',Qt::KeepEmptyParts);
        for (qsizetype i=0;i+1<lines.size();++i) {
            const auto& line=lines[i];
            if (!line.startsWith('#')) {
                out<<line<<'\n';
                continue;
            }
            for (int j=0;j<count;++j) {
                writing.check();
                const auto page=recordsForPage(j,first.size,first.paper);
                if (line=="#Records") out<<page.expand(record("record"));
                else if (line=="#Layouts") out<<page.expand(record("layout"));
                else if (line=="#Dictionary") out<<page.expand("3\n@sheet\n350\n@layout\n");
                else if (line=="#Blocks") {
                    out<<page.expand(record("beginBlock"));
                    if (j>0) {
                        out<<page.expand(record("viewport"));
                        const auto sheet=composeDrawingSheet(scene,views,resolved,j,cancel);
                        writePageEntities(out,sheet,page.values["@record"],true,nextHandle,writing);
                    }
                    out<<page.expand(record("endBlock"));
                } else if (line=="#Entities" && j==0) {
                    // CAD programs that open model space first also see the primary drawing.
                    writePageEntities(out,first,QStringLiteral("17"),false,nextHandle,writing);
                    out<<page.expand(record("viewport"));
                    writePageEntities(out,first,page.values["@record"],true,nextHandle,writing);
                }
            }
        }
        out.flush();
        if (progress) progress(99,QStringLiteral("正在保存 DXF"));
        writing.check();
        if (out.status()!=QTextStream::Ok || !file.commit())
            throw std::runtime_error(file.errorString().toStdString());
        if (progress) progress(100,QStringLiteral("DXF 图纸已保存"));
        return true;
    } catch (const std::exception& ex) {
        if (error) *error=QString::fromUtf8(ex.what());
        return false;
    }
}
} // namespace Stp
