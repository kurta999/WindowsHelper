#pragma once

#include <span>

#include <wx/grid.h>

// !\brief Declarative construction of the wxGrid controls this application uses.
//
// Eight grid constructors carried the same twenty lines - EnableEditing,
// EnableGridLines, EnableDragGridSize, SetMargins, the two drag-column calls,
// both label alignments - copied between them along with the section comments
// and, in six of the eight, an empty "// Label Appearance" heading with nothing
// underneath it. Only the columns and a handful of flags ever differed, so a
// grid now says what it *is* and this says how one is built.
namespace gui
{
// !\brief One column: its heading, and its width when the default is wrong.
struct GridColumn
{
    const char* label = "";

    // !\brief Column width in pixels; negative means leave wxGrid's default.
    int width = -1;
};

// !\brief Everything that actually differed between the eight call sites.
//
// The defaults are the majority behaviour, so a spec only states what is
// unusual about its grid.
struct GridSpec
{
    wxSize size{ 800, 600 };
    int initial_rows = 1;

    // !\brief Column headings, in column-index order. The index into this span
    // is the column number, which is what the enums in the panels count.
    std::span<const GridColumn> columns;

    wxGrid::wxGridSelectionModes selection_mode = wxGrid::wxGridSelectRows;

    // !\brief Whether to pin cell contents to the top left.
    //
    // Six of the eight grids ask for this and two do not. Keeping it explicit
    // preserves that difference rather than quietly unifying grids whose
    // appearance nobody has re-checked.
    bool default_cell_alignment = true;

    // !\brief Hide the row-label gutter entirely.
    bool hide_row_labels = false;

    // !\brief Row-label gutter width; negative means leave wxGrid's default.
    // Ignored when hide_row_labels is set.
    int row_label_width = -1;

    // !\brief Double-buffer the grid window. Worth it for grids that redraw on
    // a timer; pointless for the rest.
    bool double_buffered = false;
};

// !\brief Create a grid on `parent` and apply `spec`.
[[nodiscard]] wxGrid* BuildGrid(wxWindow* parent, const GridSpec& spec);

// !\brief Copies the grid's selected rows to the clipboard as tab-separated
// text, one line per row.
//
// !\param column_count How many leading columns to copy. The CAN log grid
//        excludes its last column, so this is not always the grid's width.
// !\return false when nothing was selected or the clipboard refused to open,
//         so the caller can decide whether to tell the user.
//
// The Modbus log, time tracker and CAN log panels each carried this as thirty
// identical lines inside their own Ctrl+C handler, down to the trailing-newline
// trim and the clipboard open/close pair.
bool CopySelectedRowsToClipboard(wxGrid& grid, int column_count);
}
