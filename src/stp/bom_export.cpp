#include "bom_export.h"
#include <QSaveFile>
#include <xlsxwriter.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <stdexcept>

namespace Stp {
namespace {
[[noreturn]] void fail(const QString& message) { throw std::runtime_error(message.toUtf8().constData()); }
void checkCancel(std::atomic_bool* cancel) {
    if (cancel && cancel->load()) fail(QStringLiteral("操作已取消"));
}
void checked(lxw_error result) {
    if (result != LXW_NO_ERROR) fail(QStringLiteral("Excel 写入失败：%1").arg(QString::fromUtf8(lxw_strerror(result))));
}
void string(lxw_worksheet* sheet, lxw_row_t row, lxw_col_t col, const QString& text, lxw_format* format=nullptr) {
    if (text.isEmpty()) { checked(worksheet_write_blank(sheet,row,col,format)); return; }
    // Explicit string writes prevent file-controlled names from being interpreted as formulas.
    checked(worksheet_write_string(sheet,row,col,text.left(32767).toUtf8().constData(),format));
}
void number(lxw_worksheet* sheet, lxw_row_t row, lxw_col_t col, double value, lxw_format* format=nullptr) {
    if (std::isfinite(value)) checked(worksheet_write_number(sheet,row,col,value,format));
    else checked(worksheet_write_blank(sheet,row,col,format));
}
void optional(lxw_worksheet* sheet, lxw_row_t row, lxw_col_t col, std::optional<double> value, lxw_format* format) {
    if (value) number(sheet,row,col,*value,format); else checked(worksheet_write_blank(sheet,row,col,format));
}
bool hasManualProperties(const CadDocument& doc) {
    return std::any_of(doc.parts.begin(),doc.parts.end(),[](const PartDefinition& part) {
        return (materialEditable(part) && part.manualMaterial.has_value())
            || (densityEditable(part) && part.manualDensityKgM3.has_value());
    });
}
struct Workbook {
    const char* buffer = nullptr;
    size_t bufferSize = 0;
    lxw_workbook* book = nullptr;
    lxw_format* heading = nullptr;
    lxw_format* decimal = nullptr;
    Workbook() {
        lxw_workbook_options options {};
        options.output_buffer = &buffer;
        options.output_buffer_size = &bufferSize;
        book = workbook_new_opt(nullptr, &options);
        if (!book) fail(QStringLiteral("无法创建 Excel 工作簿"));
        heading = workbook_add_format(book);
        decimal = workbook_add_format(book);
        if (!heading || !decimal) fail(QStringLiteral("无法创建 Excel 格式"));
        format_set_bold(heading);
        format_set_bg_color(heading, 0x154B67);
        format_set_font_color(heading, 0xFFFFFF);
        format_set_text_wrap(heading);
        format_set_num_format(decimal, "0.######");
    }
    ~Workbook() {
        if (book) workbook_close(book);
        std::free(const_cast<char*>(buffer));
    }
    lxw_worksheet* sheet(const char* name, const QStringList& headings) {
        auto* result = workbook_add_worksheet(book, name);
        if (!result) fail(QStringLiteral("无法创建 Excel 工作表"));
        checked(worksheet_set_column(result,0,lxw_col_t(headings.size()-1),20,nullptr));
        checked(worksheet_set_row(result,0,32,nullptr));
        worksheet_freeze_panes(result,1,0);
        for (int i=0; i<headings.size(); ++i) string(result,0,lxw_col_t(i),headings[i],heading);
        return result;
    }
    void finish(const QString& path, std::atomic_bool* cancel, const ProgressCallback& progress = {}) {
        checkCancel(cancel);
        if (progress) progress(-1,QStringLiteral("正在打包 Excel 工作簿…"));
        lxw_workbook* closing = book;
        book = nullptr;
        checked(workbook_close(closing));
        checkCancel(cancel);
        if (!buffer || !bufferSize) fail(QStringLiteral("Excel 输出为空"));
        QSaveFile file(path);
        if (!file.open(QIODevice::WriteOnly)) fail(file.errorString());
        try {
            checkCancel(cancel);
            for (size_t offset=0;offset<bufferSize;) {
                const auto length=qint64(std::min(bufferSize-offset,size_t(1024*1024)));
                if (progress) progress(90+int(9*offset/bufferSize),QStringLiteral("写入 Excel 工作簿…"));
                checkCancel(cancel);
                if (file.write(buffer+offset,length)!=length) fail(file.errorString());
                offset+=size_t(length);
            }
            if (progress) progress(99,QStringLiteral("保存 Excel 文件…"));
            checkCancel(cancel);
            if (!file.commit()) fail(file.errorString());
        } catch (...) {
            file.cancelWriting();
            throw;
        }
    }
};

void writePositions(Workbook& workbook, const CadDocument& doc, const QMap<int,QString>* filenames,
                    std::atomic_bool* cancel = nullptr) {
    QStringList columns {QStringLiteral("实例 ID"), QStringLiteral("实例路径"), QStringLiteral("定义 ID"),
                         QStringLiteral("零件名称"),QStringLiteral("文件名"),QStringLiteral("X mm"),
                         QStringLiteral("Y mm"),QStringLiteral("Z mm")};
    for (int row=1;row<=3;++row) for(int col=1;col<=3;++col) columns << QStringLiteral("R%1%2").arg(row).arg(col);
    auto* sheet = workbook.sheet("实例位置",columns);
    lxw_row_t row=1;
    for (const auto& occurrence : doc.occurrences) {
        checkCancel(cancel);
        if (occurrence.partIndex < 0) continue;
        if (filenames && !filenames->contains(occurrence.partIndex)) continue;
        string(sheet,row,0,occurrence.id); string(sheet,row,1,occurrence.path);
        string(sheet,row,2,doc.parts.at(occurrence.partIndex).id); string(sheet,row,3,occurrence.name);
        if (filenames) string(sheet,row,4,filenames->value(occurrence.partIndex));
        for (int axis=1;axis<=3;++axis) number(sheet,row,lxw_col_t(4+axis),occurrence.worldTransform.Value(axis,4),workbook.decimal);
        int column=8;
        for(int r=1;r<=3;++r) for(int c=1;c<=3;++c)
            number(sheet,row,lxw_col_t(column++),occurrence.worldTransform.Value(r,c),workbook.decimal);
        ++row;
    }
    checked(worksheet_set_column(sheet,1,1,60,nullptr));
    if(row>1) checked(worksheet_autofilter(sheet,0,0,row-1,16));
}
void writeDiagnostics(Workbook& workbook, const CadDocument& doc, const QStringList& extra,
                      std::atomic_bool* cancel = nullptr) {
    auto* sheet=workbook.sheet("导入诊断",{QStringLiteral("项目"),QStringLiteral("说明")});
    string(sheet,1,0,QStringLiteral("源文件")); string(sheet,1,1,doc.sourcePath);
    string(sheet,2,0,QStringLiteral("来源单位")); string(sheet,2,1,doc.sourceUnits);
    string(sheet,3,0,QStringLiteral("计量口径"));
    string(sheet,3,1,QStringLiteral("长度 mm；面积 mm²；体积 mm³；密度 kg/m³；质量 kg。空单元格表示未提供或不可计算，不能按 0 解读。"));
    string(sheet,4,0,QStringLiteral("来源与计算"));
    string(sheet,4,1,hasManualProperties(doc)
        ? QStringLiteral("名称/编号来自文件；缺失材料和密度可由人工补充，来源见零件汇总；数量来自当前范围的实际装配实例；包围盒/面积/体积为几何计算；质量仅在有效体积及文件或人工质量密度齐备时计算。人工属性仅供内部计算和 BOM，不写入拆分 STEP。旋转矩阵和位置均为原始全局坐标，未施加爆炸图变换。")
        : QStringLiteral("名称/编号/材料来自文件；数量来自实际装配实例；包围盒/面积/体积为几何计算；质量仅在有效体积及文件质量密度齐备时计算。旋转矩阵和位置均为原始全局坐标，未施加爆炸图变换。"));
    string(sheet,5,0,QStringLiteral("BOM 适用性"));
    string(sheet,5,1,QStringLiteral("几何 BOM 不等于正式 EBOM；同名不同定义分别列出。包围盒尺寸不是图纸尺寸标注。"));
    int row=6;
    for(const auto& message : doc.diagnostics+extra) {
        checkCancel(cancel);
        string(sheet,row,0,QStringLiteral("诊断")); string(sheet,row++,1,message);
    }
    checked(worksheet_set_column(sheet,1,1,110,nullptr));
}

QStringList writeHierarchy(Workbook& workbook, const CadDocument& doc, std::atomic_bool* cancel,
                           const ProgressCallback& progress) {
    auto* sheet=workbook.sheet("装配层级",{QStringLiteral("层级序号"),QStringLiteral("名称"),
        QStringLiteral("类型"),QStringLiteral("本行数量"),QStringLiteral("实例 ID"),
        QStringLiteral("父实例 ID"),QStringLiteral("层级"),QStringLiteral("定义 ID"),QStringLiteral("实例路径")});
    worksheet_activate(sheet);
    worksheet_freeze_panes(sheet,1,2);
    // A parent is the summary row above its children, matching the application tree.
    worksheet_outline_settings(sheet,LXW_TRUE,LXW_FALSE,LXW_TRUE,LXW_FALSE);
    checked(worksheet_set_column(sheet,0,0,18,nullptr));
    checked(worksheet_set_column(sheet,1,1,52,nullptr));
    checked(worksheet_set_column(sheet,2,3,14,nullptr));
    checked(worksheet_set_column(sheet,4,5,24,nullptr));
    checked(worksheet_set_column(sheet,6,6,9,nullptr));
    checked(worksheet_set_column(sheet,8,8,65,nullptr));

    // Keep descendants contiguous even if a caller's occurrence vector is not
    // already in preorder. Source sibling order and distinct instances are retained.
    std::vector<std::vector<size_t>> children(doc.occurrences.size());
    std::vector<size_t> roots;
    for(size_t i=0;i<doc.occurrences.size();++i) {
        checkCancel(cancel);
        const int parent=doc.occurrences[i].parent;
        if(parent<0) roots.push_back(i);
        else if(size_t(parent)<doc.occurrences.size()&&size_t(parent)!=i) children[size_t(parent)].push_back(i);
        else fail(QStringLiteral("装配层级包含无效父实例，未写入 Excel。"));
    }
    constexpr int maxOutlineDepth=7;
    constexpr int maxIndent=15;
    std::array<std::array<lxw_format*,maxIndent+1>,2> nameFormats {};
    auto* assemblyFormat=workbook_add_format(workbook.book);
    if(!assemblyFormat) fail(QStringLiteral("无法创建 Excel 格式"));
    format_set_bold(assemblyFormat);
    format_set_bg_color(assemblyFormat,0xEAF1F7);
    const auto nameFormat=[&](int depth,bool assembly) {
        auto*& format=nameFormats[assembly?1:0][std::min(depth,maxIndent)];
        if(!format) {
            format=workbook_add_format(workbook.book);
            if(!format) fail(QStringLiteral("无法创建 Excel 格式"));
            format_set_indent(format,uint8_t(std::min(depth,maxIndent)));
            if(assembly) {format_set_bold(format);format_set_bg_color(format,0xEAF1F7);}
        }
        return format;
    };
    struct Pending {size_t index;int depth;QString number;};
    std::vector<Pending> pending;
    for(size_t i=roots.size();i>0;--i) pending.push_back({roots[i-1],0,QString::number(qulonglong(i))});
    lxw_row_t row=1;
    size_t visited=0;
    int deepest=0;
    while(!pending.empty()) {
        if (progress && visited%std::max(size_t(1),doc.occurrences.size()/40)==0)
            progress(32+int(40*visited/doc.occurrences.size()),QStringLiteral("生成装配层级 · %1/%2").arg(visited).arg(doc.occurrences.size()));
        checkCancel(cancel);
        auto current=std::move(pending.back());pending.pop_back();
        const auto& occurrence=doc.occurrences[current.index];
        const auto& descendants=children[current.index];
        const bool assembly=occurrence.partIndex<0;
        deepest=std::max(deepest,current.depth);
        lxw_row_col_options options {};
        options.level=uint8_t(std::min(current.depth,maxOutlineDepth));
        options.hidden=current.depth>1;
        options.collapsed=current.depth==1&&!descendants.empty();
        checked(worksheet_set_row_opt(sheet,row,20,assembly?assemblyFormat:nullptr,&options));
        string(sheet,row,0,current.number);
        string(sheet,row,1,occurrence.name,nameFormat(current.depth,assembly));
        string(sheet,row,2,assembly?QStringLiteral("装配/组"):QStringLiteral("叶级产品"));
        number(sheet,row,3,1);
        string(sheet,row,4,occurrence.id);
        if(occurrence.parent>=0) string(sheet,row,5,doc.occurrences[size_t(occurrence.parent)].id);
        number(sheet,row,6,current.depth);
        string(sheet,row,7,labelEntry(occurrence.definitionLabel));
        string(sheet,row,8,occurrence.path);
        ++row;++visited;
        for(size_t i=descendants.size();i>0;--i)
            pending.push_back({descendants[i-1],current.depth+1,current.number+QLatin1Char('.')+QString::number(qulonglong(i))});
    }
    if(visited!=doc.occurrences.size()) fail(QStringLiteral("装配层级包含循环引用，未写入 Excel。"));
    // Filtering/sorting this sheet would break contiguous tree groups. The
    // independent summary and position sheets retain their existing filters.
    QStringList notes {QStringLiteral("装配层级按实际实例展开，每行数量为 1；同名零件不合并。默认显示根节点及其直接子节点，可使用 Excel 左侧 +/− 展开或收起；零件汇总按定义统计勾选范围数量。")};
    if(deepest>maxOutlineDepth)
        notes << QStringLiteral("装配最大深度为 %1（根为 0）。Excel 原生大纲最多支持 7 个嵌套分组级别；超过第 7 级的节点仍完整保留，使用层级序号、层级和实例路径区分，不能分别按更深级别折叠。名称缩进最多显示 15 级。").arg(deepest);
    return notes;
}
} // namespace

void exportBom(const CadDocument& doc, const QString& path, std::atomic_bool* cancel,
               const ProgressCallback& progress) {
    checkCancel(cancel);
    if (progress) progress(0,QStringLiteral("统计 BOM 零件数量…"));
    Workbook workbook;
    QStringList headings {QStringLiteral("序号"),QStringLiteral("定义 ID"),QStringLiteral("零件名称"),
        QStringLiteral("零件编号"),QStringLiteral("数量"),QStringLiteral("材料"),QStringLiteral("密度 kg/m³"),
        QStringLiteral("包围盒 X mm"),QStringLiteral("包围盒 Y mm"),QStringLiteral("包围盒 Z mm"),
        QStringLiteral("体积 mm³"),QStringLiteral("表面积 mm²"),QStringLiteral("单件质量 kg"),
        QStringLiteral("合计质量 kg"),QStringLiteral("有效封闭实体"),QStringLiteral("实例路径")};
    const bool manualProperties=hasManualProperties(doc);
    if(manualProperties) headings << QStringLiteral("材料来源") << QStringLiteral("密度来源") << QStringLiteral("质量来源");
    auto* summary=workbook.sheet("零件汇总",headings);
    const auto quantities=partQuantities(doc);
    for (size_t index=0;index<doc.parts.size();++index) {
        if (progress && index%std::max(size_t(1),doc.parts.size()/30)==0)
            progress(1+int(29*index/doc.parts.size()),QStringLiteral("汇总零件 · %1/%2").arg(index+1).arg(doc.parts.size()));
        checkCancel(cancel);
        const auto& part=doc.parts[index]; const lxw_row_t row=lxw_row_t(index+1);
        number(summary,row,0,double(index+1)); string(summary,row,1,part.id); string(summary,row,2,part.name);
        string(summary,row,3,part.number); number(summary,row,4,quantities[index]); string(summary,row,5,effectiveMaterial(part));
        const auto density=effectiveDensity(part), mass=effectiveMass(part);
        optional(summary,row,6,density,workbook.decimal);
        if (part.bboxValid) for(int axis=0;axis<3;++axis) number(summary,row,lxw_col_t(7+axis),part.bboxMm[axis],workbook.decimal);
        optional(summary,row,10,part.volumeMm3,workbook.decimal); optional(summary,row,11,part.areaMm2,workbook.decimal);
        optional(summary,row,12,mass,workbook.decimal);
        if(mass) number(summary,row,13,*mass*quantities[index],workbook.decimal);
        string(summary,row,14,part.validSolid?QStringLiteral("是"):QStringLiteral("否/不可确认"));
        QStringList paths;
        for(const auto& occurrence:doc.occurrences) {
            checkCancel(cancel);
            if(occurrence.partIndex==int(index)) paths<<occurrence.path;
        }
        string(summary,row,15,paths.join(QLatin1Char('\n')));
        if(manualProperties) {
            const bool manualMaterial=materialEditable(part) && part.manualMaterial.has_value();
            const bool manualDensity=densityEditable(part) && density.has_value();
            string(summary,row,16,effectiveMaterial(part).trimmed().isEmpty()?QStringLiteral("未提供")
                : manualMaterial?QStringLiteral("人工输入"):QStringLiteral("文件"));
            string(summary,row,17,!density?QStringLiteral("未提供/不可计算")
                : manualDensity?QStringLiteral("人工输入"):QStringLiteral("文件"));
            string(summary,row,18,!mass?QStringLiteral("不可计算")
                : manualDensity?QStringLiteral("几何计算＋人工密度"):QStringLiteral("几何计算＋文件密度"));
        }
    }
    if (!doc.parts.empty()) checked(worksheet_autofilter(summary,0,0,lxw_row_t(doc.parts.size()),lxw_col_t(headings.size()-1)));
    if (progress) progress(30,QStringLiteral("整理装配层级…"));
    const auto hierarchyNotes=writeHierarchy(workbook,doc,cancel,progress);
    if (progress) progress(72,QStringLiteral("写入实例位置…"));
    writePositions(workbook,doc,nullptr,cancel);
    if (progress) progress(85,QStringLiteral("写入导入诊断…"));
    writeDiagnostics(workbook,doc,hierarchyNotes,cancel);
    workbook.finish(path,cancel,progress);
    if (progress) progress(100,QStringLiteral("Excel 导出完成"));
}

void exportPartManifest(const CadDocument& doc, const QString& path,
                        const QMap<int,QString>& filenames,const QStringList& diagnostics,std::atomic_bool* cancel) {
    Workbook workbook;
    auto* sheet=workbook.sheet("零件清单",{QStringLiteral("定义 ID"),QStringLiteral("原名称"),QStringLiteral("编号"),
        QStringLiteral("文件名"),doc.occurrenceScopeApplied?QStringLiteral("本次勾选数量"):QStringLiteral("原装配总数量"),
        QStringLiteral("坐标说明")});
    const auto quantities=partQuantities(doc);
    int row=1;
    for(auto it=filenames.cbegin();it!=filenames.cend();++it) {
        checkCancel(cancel);
        const auto& part=doc.parts.at(it.key());
        string(sheet,row,0,part.id); string(sheet,row,1,part.name); string(sheet,row,2,part.number);
        string(sheet,row,3,it.value()); number(sheet,row,4,quantities.at(it.key()));
        string(sheet,row,5,QStringLiteral("零件定义自身坐标；实例位置见实例位置表。")); ++row;
    }
    if(row>1) checked(worksheet_autofilter(sheet,0,0,row-1,5));
    writePositions(workbook,doc,&filenames,cancel); writeDiagnostics(workbook,doc,diagnostics,cancel);
    workbook.finish(path,cancel);
}
} // namespace Stp
