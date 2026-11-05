/**
 * 命令层的表格：行列增删、合并拆分、三层属性与格线尺寸。
 *
 * 表格命令的主语一律是"光标所在那一格"，拒绝条件在引擎侧判定。
 * 图片、水印、纸张那几条在 edit_command_object.cpp —— 它们不是表格，放在这里只会让
 *   "改水印在哪"变成一次翻错文件的搜索。
 */
#include "core/engine/edit_command.h"
#include "core/engine/edit_command_util.h"

#include "core/doc/api/subtree.h"
#include "core/doc/api/table_grid.h"
#include "core/engine/control_spans.h"
#include "core/engine/structure_index.h"
#include "core/utils/api/utf8.h"

#include <algorithm>
#include <functional>
#include <variant>

namespace heditor {

using namespace detail;

bool EditCommand::currentTableCell(doc::CellRef* out, int* row, int* col) const {
    if (!hasFlow() || out == nullptr) return false;
    const int para = pos().caretBlock();
    const CellNode* node =
        (view_.structure == nullptr) ? nullptr : view_.structure->cells_index.nodeAt(para);
    if (node == nullptr) return false;
    const CellSlot& slot = node->slot;
    if (!doc::cellRefAt(doc(), slot.table, slot.row, slot.cell, out)) return false;
    if (row != nullptr || col != nullptr) {
        int r = 0;
        int c = 0;
        if (!doc::cellOrigin(doc(), out->table, out->cell, &r, &c)) return false;
        if (row != nullptr) *row = r;
        if (col != nullptr) *col = c;
    }
    return true;
}

bool EditCommand::caretIntoCell(NodeId table, int row, int col) {
    TableGrid grid;
    std::string why;
    if (!doc::tableGrid(doc(), table, &grid, &why)) return false;
    if (grid.rows <= 0 || grid.cols <= 0) return false;
    const int r = std::max(0, std::min(row, grid.rows - 1));
    const int c = std::max(0, std::min(col, grid.cols - 1));
    const GridCell* slot = grid.at(r, c);
    if (slot == nullptr) return false;
    // 落在合并区域里时给的是原点格 —— 光标要落进那一格的内容，不是那个格位。
    doc::CellRef target;
    if (!doc::cellRefOf(doc(), table, slot->row, slot->col, &target)) return false;
    if (view_.structure == nullptr) return false;
    for (const CellNode& n : view_.structure->cells_index.nodes) {
        if (n.slot.table != static_cast<uint64_t>(target.table)) continue;
        if (n.slot.row != target.row_index || n.slot.cell != target.cell_index) continue;
        if (n.first_block < 0 || n.first_block >= static_cast<int>(blockEntries().size())) {
            return false;
        }
        pos().setCaretAtFlow(pos().blockStart(n.first_block));
        return true;
    }
    return false;
}

bool EditCommand::commitTableBatch(doc::TableSteps&& batch, int dirty_para) {
    if (!batch.ok || batch.steps.empty()) {
        noteBlocked(doc::BlockReason::ModelRefused);
        return false;
    }
    pending_before_ = pos().selection();
    pending_after_ = pending_before_;
    if (!commit(std::move(batch.steps), dirty_para)) {
        noteBlocked(doc::BlockReason::HostRefused);
        return false;
    }
    return true;
}

bool EditCommand::insertTableRow(bool below) {
    if (!hasFlow()) return false;
    // 改表结构是设计动作：表单模式在填值、只读模式不许改。
    if (mode() != EditMode::Document) {
        noteModeBlocked();
        return false;
    }
    doc::CellRef cell;
    int row = 0;
    int col = 0;
    if (!currentTableCell(&cell, &row, &col)) {
        noteBlocked(doc::BlockReason::NotInCell);
        return false;
    }
    doc::TableSteps batch = doc::insertRow(doc(), flowIndex(), cell, below);
    if (!commitTableBatch(std::move(batch), pos().caretBlock())) return false;
    // 光标进新行的那一列：插完就接着填，是"插入行"最常见的下一步。
    caretIntoCell(cell.table, below ? row + 1 : row, col);
    return true;
}

bool EditCommand::removeTableRow() {
    if (!hasFlow()) return false;
    if (mode() != EditMode::Document) {
        noteModeBlocked();
        return false;
    }
    doc::CellRef cell;
    int row = 0;
    int col = 0;
    if (!currentTableCell(&cell, &row, &col)) {
        noteBlocked(doc::BlockReason::NotInCell);
        return false;
    }
    doc::TableSteps batch = doc::removeRow(doc(), flowIndex(), cell);
    if (!commitTableBatch(std::move(batch), pos().caretBlock())) return false;
    // 目标行号夹在删完之后的范围里：删的是最后一行时落到新的最后一行。
    caretIntoCell(cell.table, row, col);
    return true;
}

bool EditCommand::insertTableColumn(bool right) {
    if (!hasFlow()) return false;
    if (mode() != EditMode::Document) {
        noteModeBlocked();
        return false;
    }
    doc::CellRef cell;
    int row = 0;
    int col = 0;
    if (!currentTableCell(&cell, &row, &col)) {
        noteBlocked(doc::BlockReason::NotInCell);
        return false;
    }
    doc::TableSteps batch = doc::insertColumn(doc(), flowIndex(), cell, right);
    if (!commitTableBatch(std::move(batch), pos().caretBlock())) return false;
    // 插在左边时这一格整体右移一列，光标跟着它走（落在原内容上，不落到新插的空列里）。
    caretIntoCell(cell.table, row, right ? col : col + 1);
    return true;
}

bool EditCommand::removeTableColumn() {
    if (!hasFlow()) return false;
    if (mode() != EditMode::Document) {
        noteModeBlocked();
        return false;
    }
    doc::CellRef cell;
    int row = 0;
    int col = 0;
    if (!currentTableCell(&cell, &row, &col)) {
        noteBlocked(doc::BlockReason::NotInCell);
        return false;
    }
    doc::TableSteps batch = doc::removeColumn(doc(), flowIndex(), cell);
    if (!commitTableBatch(std::move(batch), pos().caretBlock())) return false;
    // 这一列没了：光标落到顶替它的那一格（同列号，夹到新的列数里）。
    caretIntoCell(cell.table, row, col);
    return true;
}

bool EditCommand::mergeTableCells() {
    if (!hasFlow()) return false;
    if (mode() != EditMode::Document) {
        noteModeBlocked();
        return false;
    }
    const std::vector<CaretResolver::CellBlocks>& blocks_of_cells = pos().cellBlocks();
    if (blocks_of_cells.size() < 2) {
        // 没有整格选区就没有"要合并的那一片"：不替用户猜"和右边那一格并"。
        noteBlocked(doc::BlockReason::NotApplicable);
        return false;
    }
    std::vector<doc::CellRef> cells;
    for (const CaretResolver::CellBlocks& cb : blocks_of_cells) {
        if (cb.empty() || cb.first < 0) {
            noteBlocked(doc::BlockReason::NotApplicable);
            return false;
        }
        const CellNode* node =
            (view_.structure == nullptr) ? nullptr : view_.structure->cells_index.nodeAt(cb.first);
        if (node == nullptr) {
            noteBlocked(doc::BlockReason::NotApplicable);
            return false;
        }
        const CellSlot& slot = node->slot;
        doc::CellRef ref;
        if (!doc::cellRefAt(doc(), slot.table, slot.row, slot.cell, &ref)) {
            noteBlocked(doc::BlockReason::NotApplicable);
            return false;
        }
        cells.push_back(ref);
    }
    const NodeId table = cells.front().table;
    doc::TableSteps batch = doc::mergeCells(doc(), flowIndex(), cells);
    // 合并之后的落点是左上角那一格：整格选区随之收成"光标在合并后的那一格里"。
    int lo_row = 0;
    int lo_col = 0;
    {
        bool found = false;
        for (const doc::CellRef& c : cells) {
            int r = 0;
            int cc = 0;
            if (!doc::cellOrigin(doc(), table, c.cell, &r, &cc)) continue;
            if (!found || r < lo_row || (r == lo_row && cc < lo_col)) {
                lo_row = r;
                lo_col = cc;
                found = true;
            }
        }
        if (!found) {
            noteBlocked(doc::BlockReason::NotApplicable);
            return false;
        }
    }
    if (!commitTableBatch(std::move(batch), pos().caretBlock())) return false;
    caretIntoCell(table, lo_row, lo_col);
    return true;
}

bool EditCommand::splitTableCell() {
    if (!hasFlow()) return false;
    if (mode() != EditMode::Document) {
        noteModeBlocked();
        return false;
    }
    doc::CellRef cell;
    int row = 0;
    int col = 0;
    if (!currentTableCell(&cell, &row, &col)) {
        noteBlocked(doc::BlockReason::NotInCell);
        return false;
    }
    doc::TableSteps batch = doc::splitCell(doc(), flowIndex(), cell);
    if (!commitTableBatch(std::move(batch), pos().caretBlock())) return false;
    // 拆完留在左上角那一格：内容在它身上，用户的注意力也在它身上。
    caretIntoCell(cell.table, row, col);
    return true;
}

NodeId EditCommand::tableAtPara(int para) const {
    if (!view_.tables || view_.structure == nullptr) return kInvalidNodeId;
    const CellRef ref = view_.structure->cellAt(para);
    if (ref.table < 0 || ref.table >= static_cast<int>(view_.tables->size())) {
        return kInvalidNodeId;
    }
    return static_cast<NodeId>((*view_.tables)[static_cast<size_t>(ref.table)].handle);
}

bool EditCommand::removeTableAtCaret() {
    if (!hasFlow()) return false;
    if (mode() != EditMode::Document) {
        noteModeBlocked();
        return false;
    }
    const NodeId id = tableAtPara(pos().caretBlock());
    if (id == kInvalidNodeId) {
        noteBlocked(doc::BlockReason::NotInTable);
        return false;
    }
    FlowPos lo = 0;
    FlowPos hi = 0;
    if (!flowIndex().intervalOf(id, &lo, &hi) || hi <= lo) {
        noteBlocked(doc::BlockReason::NotApplicable);
        return false;
    }
    // 表是文档里唯一的内容时拒绝：删完一个块都不剩，光标没有能停的地方。
    int first_b = -1;
    int last_b = -1;
    const CellRef ref = view_.structure->cellAt(pos().caretBlock());
    if (ref.table >= 0) {
        const TableSpan& span = view_.structure->tableSpan(ref.table);
        first_b = span.first_block;
        last_b = span.last_block;
    }
    if (first_b <= 0 && last_b >= static_cast<int>(blocks().size()) - 1) {
        noteBlocked(doc::BlockReason::WouldEmptyDocument);
        return false;
    }
    if (const doc::EditCheck chk = doc::canEditRange(doc(), mode(), Range{lo, hi}, view_.story);
        !chk.allowed) {
        noteBlocked(chk);
        return false;
    }
    RemoveNode r;
    r.at_flow = lo;
    std::vector<Step> steps;
    steps.push_back(Step{r});
    pending_before_ = pos().selection();
    pending_after_ = Range{lo, lo};
    const int dirty = pos().caretBlock();
    if (!commit(std::move(steps), dirty)) {
        noteBlocked(doc::BlockReason::HostRefused);
        return false;
    }
    pos().setCaretAtFlow(lo);
    return true;
}

bool EditCommand::setCellSpec(const CellPatch& patch) {
    if (!hasFlow()) return false;
    if (mode() != EditMode::Document) {
        noteModeBlocked();
        return false;
    }
    doc::CellRef cell;
    if (!currentTableCell(&cell, nullptr, nullptr)) {
        noteBlocked(doc::BlockReason::NotInCell);
        return false;
    }
    const doc::Node* n = doc::findNode(doc(), cell.cell);
    if (n == nullptr || n->kind != NodeKind::TableCell) return false;
    const auto* cur = std::get_if<CellSpec>(&n->payload);
    if (cur == nullptr) return false;

    CellSpec next = *cur;
    if (patch.v_align.has_value()) next.v_align = *patch.v_align;
    if (next == *cur) return true;  // 幂等：不提交、不进撤销栈

    SetCellSpec s;
    s.id = cell.cell;
    s.spec = next;
    s.before = *cur;
    std::vector<Step> steps;
    steps.push_back(Step{s});
    // 改记录不动光标：留着 null Range 会被当成"文档开头"。
    pending_before_ = pos().selection();
    pending_after_ = pos().selection();
    const int dirty = pos().caretBlock();
    if (!commit(std::move(steps), dirty)) {
        noteBlocked(doc::BlockReason::HostRefused);
        return false;
    }
    return true;
}

bool EditCommand::setRowSpec(const RowPatch& patch) {
    if (!hasFlow()) return false;
    if (mode() != EditMode::Document) {
        noteModeBlocked();
        return false;
    }
    doc::CellRef cell;
    if (!currentTableCell(&cell, nullptr, nullptr)) {
        noteBlocked(doc::BlockReason::NotInCell);
        return false;
    }
    const doc::Node* n = doc::findNode(doc(), cell.row);
    if (n == nullptr || n->kind != NodeKind::TableRow) return false;
    const auto* cur = std::get_if<RowSpec>(&n->payload);
    if (cur == nullptr) return false;

    RowSpec next = *cur;
    if (patch.is_header.has_value()) next.is_header = *patch.is_header;
    if (patch.can_split_by_page.has_value()) next.can_split_by_page = *patch.can_split_by_page;
    if (patch.page_break_before.has_value()) next.page_break_before = *patch.page_break_before;
    if (patch.height_pt.has_value()) {
        const float pt = *patch.height_pt;
        next.height = pt > 0.0f ? Length::abs(ptToEmu(pt)) : Length{};
    }
    if (patch.height_rule.has_value()) next.height_rule = *patch.height_rule;
    if (next == *cur) return true;

    SetRowSpec s;
    s.id = cell.row;
    s.spec = next;
    s.before = *cur;
    std::vector<Step> steps;
    steps.push_back(Step{s});
    pending_before_ = pos().selection();
    pending_after_ = pos().selection();
    const int dirty = pos().caretBlock();
    if (!commit(std::move(steps), dirty)) {
        noteBlocked(doc::BlockReason::HostRefused);
        return false;
    }
    return true;
}

bool EditCommand::setTableSpec(const TablePatch& patch) {
    if (!hasFlow()) return false;
    if (mode() != EditMode::Document) {
        noteModeBlocked();
        return false;
    }
    doc::CellRef cell;
    if (!currentTableCell(&cell, nullptr, nullptr)) {
        noteBlocked(doc::BlockReason::NotInCell);
        return false;
    }
    const doc::Node* n = doc::findNode(doc(), cell.table);
    if (n == nullptr || n->kind != NodeKind::Table) return false;
    const auto* cur = std::get_if<TableSpec>(&n->payload);
    if (cur == nullptr) return false;

    TableSpec next = *cur;
    if (patch.width_pt.has_value()) {
        const float pt = *patch.width_pt;
        next.width = pt > 0.0f ? Length::abs(ptToEmu(pt)) : Length{};
    }
    if (patch.align.has_value()) next.align = *patch.align;
    if (next == *cur) return true;

    SetTableSpec s;
    s.id = cell.table;
    s.spec = next;
    s.before = *cur;
    std::vector<Step> steps;
    steps.push_back(Step{s});
    pending_before_ = pos().selection();
    pending_after_ = pos().selection();
    const int dirty = pos().caretBlock();
    if (!commit(std::move(steps), dirty)) {
        noteBlocked(doc::BlockReason::HostRefused);
        return false;
    }
    return true;
}

/**
 * 把一张表的全部列宽钉成显式值。宽度 <= 0 的那一列保持 Auto。
 *
 * 唯一的调用方是拖列边界（EditorEngine::setTableColBoundary），宽度从排版产物里算好
 *   传进来。下限在这里夹一次：模型里不存比 kMinTableColWidthPt 更窄的列，否则格里的字
 *   会挤成一条竖线，而且那个值会原样写进文档。
 */
bool EditCommand::setTableGridCols(uint64_t handle, const std::vector<float>& widths) {
    if (!hasFlow()) return false;
    if (mode() != EditMode::Document) {
        noteModeBlocked();
        return false;
    }
    const NodeId id = static_cast<NodeId>(handle);
    const doc::Node* n = doc::findNode(doc(), id);
    if (n == nullptr || n->kind != NodeKind::Table) return false;
    const auto* cur = std::get_if<TableSpec>(&n->payload);
    if (cur == nullptr) return false;

    TableSpec next = *cur;
    next.grid_cols.clear();
    next.grid_cols.reserve(widths.size());
    float sum = 0.0f;
    for (const float w : widths) {
        if (w <= 0.0f) {
            next.grid_cols.push_back(Length{});
            continue;
        }
        const float clamped = std::max(w, doc::kMinTableColWidthPt);
        next.grid_cols.push_back(Length::abs(ptToEmu(clamped)));
        sum += clamped;
    }
    // 表宽一起钉住。不钉的话表还是"撑满版心"：各列之和超过它时整体按比例缩回去，
    //   拖右边框那一下看起来什么都没发生（列宽写入成功、读回的值也对，画面没动）。
    if (sum > 0.0f) next.width = Length::abs(ptToEmu(sum));
    if (next == *cur) return true;

    SetTableSpec s;
    s.id = id;
    s.spec = next;
    s.before = *cur;
    std::vector<Step> steps;
    steps.push_back(Step{s});
    pending_before_ = pos().selection();
    pending_after_ = pos().selection();
    if (!commit(std::move(steps), pos().caretBlock())) {
        noteBlocked(doc::BlockReason::HostRefused);
        return false;
    }
    return true;
}

/**
 * 改一行的高度。落成"不小于"：拖高之后内容多了仍能长，这是 Word 的行为。
 * 下限在这里夹一次，模型里不存比它更矮的行。
 */
bool EditCommand::setTableRowHeight(uint64_t handle, int row, float h_pt) {
    if (!hasFlow()) return false;
    if (mode() != EditMode::Document) {
        noteModeBlocked();
        return false;
    }
    doc::CellRef ref{};
    if (!doc::cellRefAt(doc(), handle, row, 0, &ref)) return false;
    const doc::Node* n = doc::findNode(doc(), ref.row);
    if (n == nullptr || n->kind != NodeKind::TableRow) return false;
    const auto* cur = std::get_if<RowSpec>(&n->payload);
    if (cur == nullptr) return false;

    RowSpec next = *cur;
    if (h_pt > 0.0f) {
        next.height = Length::abs(ptToEmu(std::max(h_pt, doc::kMinTableRowHeightPt)));
        next.height_rule = HeightRule::AtLeast;
    } else {
        next.height = Length{};
        next.height_rule = HeightRule::Auto;
    }
    if (next == *cur) return true;

    SetRowSpec s;
    s.id = ref.row;
    s.spec = next;
    s.before = *cur;
    std::vector<Step> steps;
    steps.push_back(Step{s});
    pending_before_ = pos().selection();
    pending_after_ = pos().selection();
    if (!commit(std::move(steps), pos().caretBlock())) {
        noteBlocked(doc::BlockReason::HostRefused);
        return false;
    }
    return true;
}

}  // namespace heditor
