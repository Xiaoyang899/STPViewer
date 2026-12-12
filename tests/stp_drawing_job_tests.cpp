#include "drawing_job.h"
#include <BRepPrimAPI_MakeBox.hxx>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QThread>
#include <cstdio>
#include <iostream>

namespace {
void require(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    if (argc == 4 && app.arguments().at(1) == "--stp-drawing-worker") {
        if (qEnvironmentVariableIsSet("STP_TEST_SLOW_EXACT_JOB")) {
            std::puts("{\"percent\":25,\"text\":\"test worker started\"}");
            std::fflush(stdout);
            QThread::sleep(60);
        }
        return Stp::drawingWorkerMain(app.arguments().at(2), app.arguments().at(3).toUInt());
    }
    try {
        auto doc = std::make_shared<Stp::CadDocument>();
        doc->occurrences.resize(2);
        doc->occurrences[0].partIndex = doc->occurrences[1].partIndex = 0;
        doc->occurrences[1].worldTransform.SetTranslation(gp_Vec(20,0,0));
        doc->parts.resize(1);
        doc->parts[0].shape = BRepPrimAPI_MakeBox(5,3,2).Shape();
        auto scene = Stp::makeExportScene(doc,Stp::ExportScope::Whole,{},{},{});
        std::atomic_bool cancel{false};
        const auto views = Stp::runExactDrawingJob(app.applicationFilePath(),scene,cancel,{});
        auto key = Stp::DrawingCache::key(scene);
        Stp::DrawingCache cache;
        cache.put(key,views,false);
        require(cache.get(key) && !cache.get(key)->exact, "preview cache");
        cache.put(key,views,true);
        cache.put(key,views,false);
        require(cache.get(key)->exact, "accurate results take precedence");
        require(!views[0].visible.isEmpty() && !views[1].visible.isEmpty(),"empty exact contours");
        double xMax=0.;
        for (const auto& curve : views[0].visible)
            for (const auto& p : curve) xMax=std::max(xMax,p.x());
        require(std::abs(xMax-25.)<1.e-5,"worker lost a repeated instance or its transform");
        scene.world[1].SetTranslation(gp_Vec(30,0,0));
        require(!cache.get(Stp::DrawingCache::key(scene)), "changed placement hit stale cache");
        scene.leaves.resize(1);
        require(!cache.get(Stp::DrawingCache::key(scene)), "changed scope hit stale cache");
        qputenv("STP_TEST_SLOW_EXACT_JOB","1");
        bool cancelled = false;
        QElapsedTimer timer;
        timer.start();
        try {
            Stp::runExactDrawingJob(app.applicationFilePath(),scene,cancel,
                [&](int percent,const QString&){ if(percent>0) cancel=true; });
        } catch (const std::exception&) { cancelled = cancel.load(); }
        require(cancelled && timer.elapsed()<5000,"could not interrupt a blocking exact job");
    } catch (const std::exception& e) {
        std::cerr<<e.what()<<'\n';
        return 1;
    }
    return 0;
}
