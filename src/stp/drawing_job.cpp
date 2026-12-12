#include "drawing_job.h"
#include "drawing_geometry.h"

#include <BinTools.hxx>
#include <Message_ProgressIndicator.hxx>
#include <Standard_Failure.hxx>
#include <QCryptographicHash>
#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTemporaryDir>
#include <QFileInfo>
#include <QThread>
#include <algorithm>
#include <cstdio>
#include <stdexcept>
#ifdef Q_OS_MACOS
#include <sys/sysctl.h>
#endif

namespace Stp {
QByteArray DrawingCache::key(const ExportScene& scene)
{
    QCryptographicHash hash(QCryptographicHash::Sha256);
    for (int id : scene.leaves) {
        hash.addData(QByteArrayView(reinterpret_cast<const char*>(&id), sizeof(id)));
        const auto& world = scene.world.at(id);
        for (int r = 1; r <= 3; ++r)
            for (int c = 1; c <= 4; ++c) {
                const double value = world.Value(r,c);
                hash.addData(QByteArrayView(reinterpret_cast<const char*>(&value), sizeof(value)));
            }
    }
    return hash.result();
}

std::optional<DrawingCache::Entry> DrawingCache::get(const QByteArray& key)
{
    const auto it = std::find_if(m_entries.begin(), m_entries.end(), [&](const auto& e){return e.key==key;});
    if (it == m_entries.end()) return {};
    m_entries.splice(m_entries.begin(), m_entries, it);
    return m_entries.front();
}

void DrawingCache::put(const QByteArray& key, const DrawingViews& views, bool exact)
{
    constexpr qsizetype budget = 128 * 1024 * 1024;
    qsizetype bytes = sizeof(Entry);
    for (const auto& view : views)
        for (const auto* lines : {&view.visible, &view.hidden})
            for (const auto& line : *lines) bytes += sizeof(QPolygonF) + line.size()*sizeof(QPointF);
    if (auto previous = get(key)) {
        if (previous->exact && !exact) return;
        m_bytes -= previous->bytes;
        m_entries.pop_front();
    }
    if (bytes > budget) return;
    while (m_entries.size() >= 4 || m_bytes + bytes > budget) {
        m_bytes -= m_entries.back().bytes;
        m_entries.pop_back();
    }
    m_entries.push_front({key, views, exact, bytes});
    m_bytes += bytes;
}

namespace {
qint64 parallelSceneBudget()
{
    constexpr qint64 mib = 1024 * 1024;
#ifdef Q_OS_MACOS
    uint64_t ramBytes = 0;
    size_t length = sizeof(ramBytes);
    if (sysctlbyname("hw.memsize", &ramBytes, &length, nullptr, 0)==0 && ramBytes)
        return std::clamp<qint64>(qint64(ramBytes / 256), 16*mib, 384*mib);
#endif
    return 96*mib;
}

class SnapshotProgress final : public Message_ProgressIndicator {
public:
    explicit SnapshotProgress(const std::atomic_bool& cancel) : m_cancel(cancel) {}
    Standard_Boolean UserBreak() override { return m_cancel.load(); }
protected:
    void Show(const Message_ProgressScope&, Standard_Boolean) override {}
private:
    const std::atomic_bool& m_cancel;
};

void checkCancel(const std::atomic_bool& cancel)
{
    if (cancel.load()) throw std::runtime_error("操作已取消");
}

void openFile(QFile& file, QIODevice::OpenMode mode)
{
    if (!file.open(mode)) throw std::runtime_error(file.errorString().toStdString());
}

QString shapePath(const QDir& dir, int index)
{
    return dir.filePath(QStringLiteral("part-%1.brep").arg(index));
}

// One BRep per included definition. Instance matrices are kept separately so
// a repeated component is serialized only once, with its local geometry intact.
qint64 writeScene(const QDir& dir, const ExportScene& scene, const std::atomic_bool& cancel)
{
    QFile manifest(dir.filePath("instances"));
    openFile(manifest, QIODevice::WriteOnly);
    QDataStream out(&manifest);
    std::map<int, int> definitions;
    std::vector<qint64> sizes;
    qint64 expandedBytes = 0;
    Handle(SnapshotProgress) indicator = new SnapshotProgress(cancel);
    for (int id : scene.leaves) {
        checkCancel(cancel);
        const int part = scene.document->occurrences.at(id).partIndex;
        const auto [it, inserted] = definitions.emplace(part, int(definitions.size()));
        if (inserted) {
            const bool written = BinTools::Write(drawingShape(scene,part),
                shapePath(dir,it->second).toUtf8().constData(), false, false,
                BinTools_FormatVersion_CURRENT, indicator->Start());
            checkCancel(cancel);
            if (!written) throw std::runtime_error("无法写入精确投影所需的临时几何文件");
            sizes.push_back(QFileInfo(shapePath(dir,it->second)).size());
        }
        expandedBytes += sizes.at(it->second);
        out << qint32(it->second);
        const auto& world = scene.world.at(id);
        for (int r = 1; r <= 3; ++r)
            for (int c = 1; c <= 4; ++c) out << world.Value(r,c);
    }
    if (out.status() != QDataStream::Ok || !manifest.flush())
        throw std::runtime_error("无法写入精确投影实例位置");
    return expandedBytes;
}

ExportScene readScene(const QDir& dir)
{
    auto document = std::make_shared<CadDocument>();
    ExportScene scene;
    scene.document = document;
    QFile manifest(dir.filePath("instances"));
    openFile(manifest, QIODevice::ReadOnly);
    QDataStream in(&manifest);
    while (!in.atEnd()) {
        qint32 index;
        in >> index;
        double m[12] = {};
        for (double& v : m) in >> v;
        if (in.status()!=QDataStream::Ok || index < 0 || size_t(index)>document->parts.size())
            throw std::runtime_error("精确投影实例位置损坏");
        if (size_t(index)==document->parts.size()) {
            PartDefinition part;
            if (!BinTools::Read(part.shape, shapePath(dir,index).toUtf8().constData()) || part.shape.IsNull())
                throw std::runtime_error("无法读取精确投影几何");
            document->parts.push_back(std::move(part));
        }
        const int id = int(document->occurrences.size());
        Occurrence occurrence;
        occurrence.partIndex = index;
        occurrence.worldTransform.SetValues(m[0],m[1],m[2],m[3],m[4],m[5],m[6],m[7],m[8],m[9],m[10],m[11]);
        scene.world[id] = occurrence.worldTransform;
        scene.leaves.push_back(id);
        document->occurrences.push_back(std::move(occurrence));
    }
    return scene;
}
}

int drawingWorkerMain(const QString& directory, unsigned viewMask)
{
    try {
        if (viewMask == 0 || viewMask > 15) throw std::runtime_error("无效的精确投影视图");
        const QDir dir(directory);
        const auto scene = readScene(dir);
        std::atomic_bool cancel = false;
        auto views = makeDrawingViewSubset(scene, cancel, [](int percent, const QString& text) {
            const auto line = QJsonDocument(QJsonObject{{"percent",percent},{"text",text}}).toJson(QJsonDocument::Compact);
            std::fwrite(line.constData(), 1, size_t(line.size()), stdout);
            std::fputc('\n', stdout);
            std::fflush(stdout);
        }, viewMask);
        QFile result(dir.filePath(QStringLiteral("views-%1").arg(viewMask)));
        openFile(result, QIODevice::WriteOnly);
        QDataStream stream(&result);
        for (size_t v = 0; v < views.size(); ++v)
            if (viewMask & (1u << v)) stream << views[v].visible << views[v].hidden;
        if (stream.status()!=QDataStream::Ok || !result.flush())
            throw std::runtime_error("无法写入精确投影结果");
        return 0;
    } catch (const Standard_Failure& error) {
        std::fprintf(stderr, "%s\n", error.GetMessageString());
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
    }
    return 1;
}

DrawingViews runExactDrawingJob(const QString& program, const ExportScene& scene,
                               std::atomic_bool& cancel, const ProgressCallback& progress)
{
    QTemporaryDir temp;
    if (!temp.isValid()) throw std::runtime_error("无法创建精确投影临时目录");
    const QDir dir(temp.path());
    if (progress) progress(0, QStringLiteral("准备精确投影几何…"));
    const qint64 expandedBytes = writeScene(dir, scene, cancel);
    checkCancel(cancel);
    // Separate processes own their OCCT topology caches. The largest scenes
    // keep one HLR data set in memory. Both workers read the same snapshot.
    const bool parallel = QThread::idealThreadCount() >= 4 && expandedBytes <= parallelSceneBudget();
    const std::vector<unsigned> masks = parallel ? std::vector<unsigned>{2, 1, 4, 8}
                                                 : std::vector<unsigned>{15};
    struct Slot {
        QProcess process;
        unsigned mask = 0;
        int percent = 0;
    };
    std::array<Slot, 2> workers;
    size_t next = 0, finished = 0;
    DrawingViews views;
    try {
        while (finished < masks.size()) {
            checkCancel(cancel);
            for (auto& slot : workers) {
                auto& worker = slot.process;
                if (!slot.mask) {
                    if (next >= masks.size()) continue;
                    slot.mask = masks[next++];
                    slot.percent = 0;
                    worker.start(program, {"--stp-drawing-worker", temp.path(), QString::number(slot.mask)});
                    if (!worker.waitForStarted()) throw std::runtime_error(worker.errorString().toStdString());
                }
                const bool done = worker.waitForFinished(30) || worker.state()==QProcess::NotRunning;
                while (worker.canReadLine()) {
                    const auto event = QJsonDocument::fromJson(worker.readLine()).object();
                    if (!event.contains("percent")) continue;
                    slot.percent = std::clamp(event["percent"].toInt(), 0, 100);
                    const int percent = (int(finished)*100 + workers[0].percent + workers[1].percent) / int(masks.size());
                    if (progress) progress(percent, event["text"].toString());
                }
                checkCancel(cancel);
                if (!done) continue;
                if (worker.exitStatus()!=QProcess::NormalExit || worker.exitCode()!=0) {
                    QString error = QString::fromUtf8(worker.readAllStandardError()).trimmed().right(2000);
                    throw std::runtime_error((error.isEmpty() ? QStringLiteral("精确投影进程未能完成") : error).toStdString());
                }
                QFile result(dir.filePath(QStringLiteral("views-%1").arg(slot.mask)));
                openFile(result, QIODevice::ReadOnly);
                QDataStream in(&result);
                for (size_t v = 0; v < views.size(); ++v) {
                    if (slot.mask & (1u << v)) in >> views[v].visible >> views[v].hidden;
                }
                if (in.status()!=QDataStream::Ok) throw std::runtime_error("精确投影结果不完整");
                ++finished;
                slot.mask = 0;
                slot.percent = 0;
            }
        }
    } catch (...) {
        for (auto& slot : workers)
            if (slot.process.state() != QProcess::NotRunning) slot.process.kill();
        for (auto& slot : workers)
            if (slot.process.state() != QProcess::NotRunning) slot.process.waitForFinished(-1);
        throw;
    }
    return views;
}
} // namespace Stp
