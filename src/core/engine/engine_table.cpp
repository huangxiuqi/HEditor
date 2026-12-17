/**
 * 表格的用户命令：插删行列、合并拆分、三层记录的属性修改，以及两条读（现状与落点归属）。
 *
 * 结构操作全是"一批步骤 + 一次提交"，与插入表格同一条路；重排在这里补，画面交给调用方
 * 按命令交代的 present 收尾，所以这里没有第二套刷新逻辑。
 */
#include "core/engine/api/engine.h"
#include "core/engine/engine_impl.h"

#include "core/doc/api/table_ops.h"
#include "core/engine/api/payload_schema.h"
#include "core/engine/page_geometry.h"
#include "core/utils/api/units.h"

#include <cmath>
#include <sstream>

namespace heditor {

namespace {

/**
 * 一条长度记录折成磅。Auto 与相对长度给 -1（"没有绝对尺寸"）。
 * @param len 长度
 * @return 磅值；不是绝对长度时为 -1
 */
float ptOfLength(const Length& len) {
    return len.kind == LengthKind::Abs ? static_cast<float>(emuToPt(len.abs_emu)) : -1.0f;
}

/**
 * 拖格线时"落在格线附近"的容差（磅）。
 *
 * 2 磅在 96 dpi 下约 2.7 个设备像素：格线本身占 1 像素，合起来是一条按得稳、又不会盖住
 * 格内文字的窄带。再宽就会把"贴着列边落光标"的那几磅吃掉 —— 那里点下去该是文字光标。
 */
constexpr float kGridLineTolPt = 2.0f;

}  // namespace

EditOutcome EditorEngine::tableOp(TableOp op) {
    if (!impl_->loaded_) return {};
    bool ok = false;
    switch (op) {
        case TableOp::InsertRowAbove:
            ok = impl_->edit_.insertTableRow(false);
            break;
        case TableOp::InsertRowBelow:
            ok = impl_->edit_.insertTableRow(true);
            break;
        case TableOp::RemoveRow:
            ok = impl_->edit_.removeTableRow();
            break;
        case TableOp::InsertColumnLeft:
            ok = impl_->edit_.insertTableColumn(false);
            break;
        case TableOp::InsertColumnRight:
            ok = impl_->edit_.insertTableColumn(true);
            break;
        case TableOp::RemoveColumn:
            ok = impl_->edit_.removeTableColumn();
            break;
        case TableOp::MergeCells:
            ok = impl_->edit_.mergeTableCells();
            break;
        case TableOp::SplitCell:
            ok = impl_->edit_.splitTableCell();
            break;
        case TableOp::RemoveTable:
            ok = impl_->edit_.removeTableAtCaret();
            break;
    }
    if (!ok) return {};
    // 改结构必然换行数与格位：整篇可能换页，重排之后才画。
    relayout();
    return {true, Present::RepaintAfterEdit, {}};
}

EditOutcome EditorEngine::setCellSpec(const CellPatch& patch) {
    if (!impl_->loaded_) return {};
    if (!impl_->edit_.setCellSpec(patch)) return {};
    relayout();
    return {true, Present::RepaintAfterEdit, {}};
}

EditOutcome EditorEngine::setRowSpec(const RowPatch& patch) {
    if (!impl_->loaded_) return {};
    if (!impl_->edit_.setRowSpec(patch)) return {};
    relayout();
    return {true, Present::RepaintAfterEdit, {}};
}

EditOutcome EditorEngine::setTableSpec(const TablePatch& patch) {
    if (!impl_->loaded_) return {};
    if (!impl_->edit_.setTableSpec(patch)) return {};
    relayout();
    return {true, Present::RepaintAfterEdit, {}};
}

/**
 * 点所在的表格栅格：宿主拖拽列边界 / 行边界时用它换算指针位置。
 *
 * 折页与 imageAtPt 同一条（按宿主摆页的像素步距），两处各写一套的话页号会各自累出偏差。
 */
std::string EditorEngine::tableGridJson(float x_pt_doc, float y_pt_doc) const {
    std::ostringstream o;
    o.setf(std::ios::fixed);
    o.precision(2);
    // 页眉页脚里的表与正文同一套读数：换一份排版、把落页位移退掉即可。
    int page = 0;
    float local_y = 0.0f;
    if (!activePageRef(y_pt_doc, &page, &local_y)) {
        return pk::checked(pk::table_grid::kSpec, "{\"ok\":false}");
    }
    // 片段只有一页：排版里的页号恒 0，而对外报的页号是它钉住的那一页；行带位置要加回
    //   落页位移 —— 宿主拿它画拖拽预览，报片段坐标就会画到页顶上去。
    const int layout_page = impl_->story_.isBody() ? page : 0;
    const float dyp = impl_->activeDyPt();
    for (const PlacedTable& pt : impl_->activeContent().layout.placed_tables) {
        if (pt.cellAtPt(layout_page, x_pt_doc, local_y, kCellHitTolX, kCellHitTolY) == nullptr) {
            continue;
        }
        o << "{\"ok\":true,\"table\":" << pt.handle << ",\"page\":" << page << ",\"x\":" << pt.x
          << ",\"w\":" << pt.w << ",\"cols\":[";
        for (size_t i = 0; i < pt.col_x.size(); ++i) {
            if (i != 0) o << ",";
            o << pt.col_x[i];
        }
        o << "],\"rows\":[";
        bool first_row = true;
        for (const PlacedRow& r : pt.placed) {
            if (r.page != layout_page) continue;
            if (!first_row) o << ",";
            first_row = false;
            o << "{\"row\":" << r.row << ",\"y\":" << (r.y + dyp) << ",\"h\":" << r.h << "}";
        }
        o << "]}";
        return pk::checked(pk::table_grid::kSpec, o.str());
    }
    return pk::checked(pk::table_grid::kSpec, "{\"ok\":false}");
}

bool EditorEngine::tableGridLineAt(float x_pt_doc, float y_pt_doc, uint64_t* table, int* col,
                                   int* row) const {
    if (table != nullptr) *table = 0;
    if (col != nullptr) *col = 0;
    if (row != nullptr) *row = -1;
    int page = 0;
    float local_y = 0.0f;
    if (!activePageRef(y_pt_doc, &page, &local_y)) return false;
    const int layout_page = impl_->story_.isBody() ? page : 0;
    for (const PlacedTable& pt : impl_->activeContent().layout.placed_tables) {
        if (x_pt_doc < pt.x - 1.0f || x_pt_doc > pt.x + pt.w + 1.0f) continue;
        // 纵向只认本页的行带。不判的话整页高度都是"格线"，表格上方那段空白与页边距
        //   也会给出拖拽光标，而按下去查几何时又找不到可拖的线 —— 鼠标能瞄、拖不动。
        //   这一份行带同时也是"本页有没有这张表"的答案，不再另问 hasRowsOnPage。
        float band_lo = 0.0f;
        float band_hi = 0.0f;
        bool band_any = false;
        for (const PlacedRow& r : pt.placed) {
            if (r.page != layout_page) continue;
            if (!band_any) {
                band_lo = r.y;
                band_hi = r.y + r.h;
                band_any = true;
            } else {
                band_lo = std::min(band_lo, r.y);
                band_hi = std::max(band_hi, r.y + r.h);
            }
        }
        if (!band_any) continue;
        if (local_y < band_lo - kGridLineTolPt || local_y > band_hi + kGridLineTolPt) continue;
        // 列边界取最近的一条：col_x 是含首尾的绝对边界序列，1..n 都算 —— 最后一条是
        //   表的右边框，拖它改的是最后一列（表宽跟着走）。没有它，用户只能把表往里改窄，
        //   没法加宽。
        //
        //   先定位指针落在哪一格位，再问"这一行在这里有没有竖线"：合并区内部画面上没有线，
        //   那里就不该出拖拽光标。竖向的位置用 rowIndexAt，与点在格里归哪一行同一个口径。
        const int row_at = pt.rowIndexAt(layout_page, local_y, kGridLineTolPt);
        int col_at = -1;
        for (int c = 0; c < pt.cols && c + 1 < static_cast<int>(pt.col_x.size()); ++c) {
            const float lo = pt.x + pt.col_x[static_cast<size_t>(c)];
            const float hi = pt.x + pt.col_x[static_cast<size_t>(c) + 1];
            if (x_pt_doc >= lo - kGridLineTolPt && x_pt_doc <= hi + kGridLineTolPt) {
                col_at = c;
                break;
            }
        }
        int hit_col = 0;
        float col_dist = kGridLineTolPt;
        if (row_at >= 0) {
            for (size_t i = 1; i < pt.col_x.size(); ++i) {
                if (!pt.colLineAt(row_at, static_cast<int>(i))) continue;
                const float d = std::fabs(x_pt_doc - (pt.x + pt.col_x[i]));
                if (d <= col_dist) {
                    col_dist = d;
                    hit_col = static_cast<int>(i);
                }
            }
        }
        // 行边界：这一行与下一行都在本页之间才算 —— 跨页那条是页边界，拖它没有语义。
        //   表尾那一行的下边是表的底框（没有下一行），照拖，改的是最后一行的高度。
        //   被切开的那半行（cont_bottom）也不拖：那里是页边界，同上。
        int hit_row = -1;
        float row_dist = kGridLineTolPt;
        for (size_t i = 0; col_at >= 0 && i < pt.placed.size(); ++i) {
            if (pt.placed[i].page != layout_page) continue;
            if (pt.placed[i].cont_bottom) continue;
            const bool last_row = (pt.placed[i].row == pt.rows - 1);
            if (!last_row && (i + 1 >= pt.placed.size() || pt.placed[i + 1].page != layout_page))
                continue;
            if (!pt.rowLineAt(pt.placed[i].row + 1, col_at)) continue;
            const float d = std::fabs(local_y - (pt.placed[i].y + pt.placed[i].h));
            if (d <= row_dist) {
                row_dist = d;
                hit_row = pt.placed[i].row;
            }
        }
        if (hit_col == 0 && hit_row < 0) continue;
        if (table != nullptr) *table = pt.handle;
        if (col != nullptr) *col = hit_col;
        if (row != nullptr) *row = hit_row;
        return true;
    }
    return false;
}

bool EditorEngine::tableColWidthsOf(uint64_t handle, std::vector<float>* widths) const {
    for (const PlacedTable& pt : impl_->activeContent().layout.placed_tables) {
        if (pt.handle != handle) continue;
        if (pt.col_x.size() < 2) return false;
        widths->clear();
        widths->reserve(pt.col_x.size() - 1);
        for (size_t i = 0; i + 1 < pt.col_x.size(); ++i) {
            widths->push_back(pt.col_x[i + 1] - pt.col_x[i]);
        }
        return true;
    }
    return false;
}

bool EditorEngine::tableRowHeightOf(uint64_t handle, int row, float* h_pt) const {
    for (const PlacedTable& pt : impl_->activeContent().layout.placed_tables) {
        if (pt.handle != handle) continue;
        bool found = false;
        float sum = 0.0f;
        // 一行被分页切成几段时，几段加起来才是这一行的高度。
        for (const PlacedRow& r : pt.placed) {
            if (r.row != row) continue;
            sum += r.h;
            found = true;
        }
        if (!found) return false;
        *h_pt = sum;
        return true;
    }
    return false;
}

float EditorEngine::tableColShift(uint64_t handle, int boundary, float dx_pt) const {
    std::vector<float> widths;
    if (!tableColWidthsOf(handle, &widths)) return std::nanf("");
    if (boundary < 1 || boundary > static_cast<int>(widths.size())) return std::nanf("");
    const std::vector<float> next = doc::shiftTableColumnBoundary(widths, boundary, dx_pt);
    return next[static_cast<size_t>(boundary - 1)] - widths[static_cast<size_t>(boundary - 1)];
}

float EditorEngine::tableRowShift(uint64_t handle, int row, float dy_pt) const {
    float h0 = 0.0f;
    if (!tableRowHeightOf(handle, row, &h0)) return std::nanf("");
    return doc::shiftTableRowHeight(h0, dy_pt) - h0;
}

EditOutcome EditorEngine::setTableColBoundary(uint64_t handle, int boundary, float dx_pt) {
    if (!impl_->loaded_) return {};
    std::vector<float> widths;
    if (!tableColWidthsOf(handle, &widths)) return {};
    if (boundary < 1 || boundary > static_cast<int>(widths.size())) return {};
    if (!impl_->edit_.setTableGridCols(handle,
                                       doc::shiftTableColumnBoundary(widths, boundary, dx_pt)))
        return {};
    relayout();
    return {true, Present::RepaintAfterEdit, {}};
}

EditOutcome EditorEngine::setTableRowBoundary(uint64_t handle, int row, float dy_pt) {
    if (!impl_->loaded_) return {};
    float h0 = 0.0f;
    if (!tableRowHeightOf(handle, row, &h0)) return {};
    if (!impl_->edit_.setTableRowHeight(handle, row, doc::shiftTableRowHeight(h0, dy_pt)))
        return {};
    relayout();
    return {true, Present::RepaintAfterEdit, {}};
}

bool EditorEngine::canTableOp(TableOp op) const {
    const StoryContent& content = impl_->activeContent();
    if (!impl_->loaded_ || !impl_->session_ || !content.flow.has_value()) return false;
    // 改结构是设计动作：表单模式与只读模式下表格是锁住的。
    if (impl_->mode_ != EditMode::Document) return false;
    const LayoutTable* table = nullptr;
    const LayoutCell* cell = layoutCellAt(caretBlock(), &table);
    if (cell == nullptr || table == nullptr) return false;

    const doc::Doc& doc = document();
    doc::CellRef ref;
    if (!doc::cellRefOf(doc, static_cast<NodeId>(table->handle), cell->row, cell->cell, &ref)) {
        return false;
    }
    const doc::FlowIndex& flow = *content.flow;

    // 干跑：造一批步骤就知道成不成，与真正执行走的是同一批构造函数。
    switch (op) {
        case TableOp::InsertRowAbove:
            return doc::insertRow(doc, flow, ref, false).ok;
        case TableOp::InsertRowBelow:
            return doc::insertRow(doc, flow, ref, true).ok;
        case TableOp::RemoveRow:
            return doc::removeRow(doc, flow, ref).ok;
        case TableOp::InsertColumnLeft:
            return doc::insertColumn(doc, flow, ref, false).ok;
        case TableOp::InsertColumnRight:
            return doc::insertColumn(doc, flow, ref, true).ok;
        case TableOp::RemoveColumn:
            return doc::removeColumn(doc, flow, ref).ok;
        case TableOp::MergeCells: {
            // 合并的主语是整格选区，不是光标所在那一格。
            std::vector<doc::CellRef> cells;
            for (const CaretResolver::CellBlocks& cb : impl_->caret_.cellBlocks()) {
                if (cb.empty() || cb.first < 0 ||
                    cb.first >= static_cast<int>(content.stream.full().size())) {
                    return false;
                }
                const CellNode* node = content.structure.cells_index.nodeAt(cb.first);
                if (node == nullptr) return false;
                const CellSlot& slot = node->slot;
                doc::CellRef one;
                if (!doc::cellRefOf(doc, slot.table, slot.row, slot.cell, &one)) return false;
                cells.push_back(one);
            }
            if (cells.size() < 2) return false;
            return doc::mergeCells(doc, flow, cells).ok;
        }
        case TableOp::SplitCell:
            return doc::splitCell(doc, flow, ref).ok;
        case TableOp::RemoveTable: {
            // 删整张表只要求光标在表里；"文档不能只剩零个块"这条由命令层再挡一次。
            FlowPos lo = 0;
            FlowPos hi = 0;
            if (!flow.intervalOf(static_cast<NodeId>(table->handle), &lo, &hi) || hi <= lo) {
                return false;
            }
            return doc::canEditRange(doc, impl_->mode_, Range{lo, hi}, impl_->story_).allowed;
        }
    }
    return false;
}

std::string EditorEngine::tableStateJson() const {
    const int at_block = caretBlock();
    const LayoutTable* table = nullptr;
    const LayoutCell* cell = layoutCellAt(at_block, &table);
    if (!impl_->loaded_ || !impl_->session_ || cell == nullptr || table == nullptr) {
        std::ostringstream none;
        none << "{\"inTable\":0,\"rows\":0,\"cols\":0,\"widthPt\":-1,\"align\":0,\"headerRows\":0"
             << ",\"row\":0,\"rowHeader\":0,\"rowSplit\":0,\"rowBreak\":0,\"heightPt\":-1"
             << ",\"heightRule\":0,\"cellRow\":0,\"cellCol\":0,\"rowSpan\":1,\"colSpan\":1"
             << ",\"vAlign\":0,\"selCells\":0,\"selRows\":0,\"selCols\":0"
             << ",\"canInsertRow\":0,\"canRemoveRow\":0,\"canInsertColumn\":0"
             << ",\"canRemoveColumn\":0,\"canMerge\":0,\"canSplit\":0,\"canRemoveTable\":0}";
        return pk::checked(pk::table_state::kSpec, none.str());
    }

    const doc::Doc& doc = document();
    const TableSpec table_spec = [&]() {
        const doc::Node* n = doc::findNode(doc, static_cast<NodeId>(table->handle));
        if (n == nullptr) return TableSpec{};
        const auto* s = std::get_if<TableSpec>(&n->payload);
        return s == nullptr ? TableSpec{} : *s;
    }();

    // 标题行是逐行开关，"几行"只是数出来的：遇到第一个非标题行就停。
    int header_rows = 0;
    {
        const doc::Node* t = doc::findNode(doc, static_cast<NodeId>(table->handle));
        if (t != nullptr) {
            for (const doc::Node* row : doc::rowsOf(*t)) {
                const auto* rs = std::get_if<RowSpec>(&row->payload);
                if (rs == nullptr || !rs->is_header) break;
                ++header_rows;
            }
        }
    }

    RowSpec row_spec;
    doc::CellRef ref;
    if (doc::cellRefOf(doc, static_cast<NodeId>(table->handle), cell->row, cell->cell, &ref)) {
        if (const doc::Node* n = doc::findNode(doc, ref.row)) {
            if (const auto* rs = std::get_if<RowSpec>(&n->payload)) row_spec = *rs;
        }
    }
    CellSpec cell_spec;
    if (ref.cell != kInvalidNodeId) {
        if (const doc::Node* n = doc::findNode(doc, ref.cell)) {
            if (const auto* cs = std::get_if<CellSpec>(&n->payload)) cell_spec = *cs;
        }
    }

    // 整格选区的范围：格数直接数，行/列范围按格的坐标包络算。没有整格选区时三项都是 0。
    int sel_cells = 0;
    int sel_lo_row = 0;
    int sel_hi_row = 0;
    int sel_lo_col = 0;
    int sel_hi_col = 0;
    bool sel_any = false;
    for (const CaretResolver::CellBlocks& cb : impl_->caret_.cellBlocks()) {
        if (cb.empty()) continue;
        const int para = cb.first;
        if (para < 0 || para >= static_cast<int>(impl_->body_.stream.full().size())) continue;
        const CellNode* node = impl_->body_.structure.cells_index.nodeAt(para);
        if (node == nullptr) continue;
        const CellSlot& slot = node->slot;
        ++sel_cells;
        if (!sel_any || slot.row < sel_lo_row) sel_lo_row = slot.row;
        if (!sel_any || slot.row > sel_hi_row) sel_hi_row = slot.row;
        if (!sel_any || slot.col < sel_lo_col) sel_lo_col = slot.col;
        if (!sel_any || slot.col > sel_hi_col) sel_hi_col = slot.col;
        sel_any = true;
    }

    std::ostringstream o;
    o << "{\"inTable\":1";
    o << ",\"rows\":" << table->rows;
    o << ",\"cols\":" << table->cols;
    o << ",\"widthPt\":" << ptOfLength(table_spec.width);
    o << ",\"align\":" << static_cast<int>(table_spec.align);
    o << ",\"headerRows\":" << header_rows;
    o << ",\"row\":" << cell->row;
    o << ",\"rowHeader\":" << (row_spec.is_header ? 1 : 0);
    o << ",\"rowSplit\":" << (row_spec.can_split_by_page ? 1 : 0);
    o << ",\"rowBreak\":" << (row_spec.page_break_before ? 1 : 0);
    o << ",\"heightPt\":" << ptOfLength(row_spec.height);
    o << ",\"heightRule\":" << static_cast<int>(row_spec.height_rule);
    o << ",\"cellRow\":" << cell->row;
    // 列号是网格列，不是"行里的第几个孩子"：横向合并之后两者不同，面板按格号显示会把
    //   用户指到错的那一列上。
    o << ",\"cellCol\":" << cell->col;
    o << ",\"rowSpan\":" << cell_spec.row_span;
    o << ",\"colSpan\":" << cell_spec.col_span;
    o << ",\"vAlign\":" << static_cast<int>(cell_spec.v_align);
    o << ",\"selCells\":" << sel_cells;
    o << ",\"selRows\":" << (sel_any ? sel_hi_row - sel_lo_row + 1 : 0);
    o << ",\"selCols\":" << (sel_any ? sel_hi_col - sel_lo_col + 1 : 0);
    // 六条结构命令的可用性：宿主据此置灰，不自己重算前置条件。
    o << ",\"canInsertRow\":" << (canTableOp(TableOp::InsertRowAbove) ? 1 : 0);
    o << ",\"canRemoveRow\":" << (canTableOp(TableOp::RemoveRow) ? 1 : 0);
    o << ",\"canInsertColumn\":" << (canTableOp(TableOp::InsertColumnRight) ? 1 : 0);
    o << ",\"canRemoveColumn\":" << (canTableOp(TableOp::RemoveColumn) ? 1 : 0);
    o << ",\"canMerge\":" << (canTableOp(TableOp::MergeCells) ? 1 : 0);
    o << ",\"canSplit\":" << (canTableOp(TableOp::SplitCell) ? 1 : 0);
    o << ",\"canRemoveTable\":" << (canTableOp(TableOp::RemoveTable) ? 1 : 0);
    o << "}";
    return pk::checked(pk::table_state::kSpec, o.str());
}

std::string EditorEngine::contextTargetJson(float x_pt_doc, float y_pt_doc) const {
    // 这里的"是不是落在正文上"与落点归属都要：正文上才谈得上控件与表格，
    //   归属决定这一下是点进了字段还是点在了正文。
    const HitResult hit = hitTestPt(x_pt_doc, y_pt_doc);
    const bool on_text = hit.ok;
    const int owner = hit.owner;
    const ImageHit image = imageAtPt(x_pt_doc, y_pt_doc);

    const LayoutTable* table = nullptr;
    const int at_block = on_text ? blockForFlow(hit.pos) : -1;
    const LayoutCell* cell = on_text ? layoutCellAt(at_block, &table) : nullptr;

    // 优先级 = 最具体的那个：图片画在最上层，先认它；控件是行内容器，其次；表格再次。
    int kind = -1;
    if (image.index >= 0) {
        kind = 3;
    } else if (on_text && owner >= 0) {
        kind = 2;
    } else if (cell != nullptr && table != nullptr) {
        kind = 1;
    } else if (on_text) {
        kind = 0;
    }

    std::ostringstream o;
    o << "{\"kind\":" << kind;
    o << ",\"flow\":" << (on_text ? hit.pos : -1);
    // 这一点在不在当前选区里。右键落在选区里时选区要留着（Word 同一条）：塌掉插入点会
    //   把整格选区一起塌成格内光标，随后"合并/拆分"就都是灰的。判定用包络，与"选了什么"
    //   同一把尺子（selection() 在整格时给的就是吸附到格边界的那一对）。
    const Range sel = selection();
    const bool in_sel = on_text && !sel.empty() && hit.pos >= sel.begin() && hit.pos <= sel.end();
    o << ",\"sel\":" << (in_sel ? 1 : 0);
    o << ",\"cellBlock\":" << at_block;
    o << ",\"cellTable\":" << (cell != nullptr && table != nullptr ? table->handle : 0);
    o << ",\"cellRow\":" << (cell != nullptr ? cell->row : -1);
    o << ",\"cellCol\":" << (cell != nullptr ? cell->cell : -1);
    o << ",\"control\":" << (on_text ? owner : -1);
    o << ",\"image\":" << image.index;
    o << "}";
    return pk::checked(pk::context_target::kSpec, o.str());
}

}  // namespace heditor
