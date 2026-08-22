#include "pch.hpp"

#include "GridBuilder.hpp"

namespace gui
{
wxGrid* BuildGrid(wxWindow* parent, const GridSpec& spec)
{
    auto* grid = new wxGrid(parent, wxID_ANY, wxDefaultPosition, spec.size, 0);

    grid->CreateGrid(spec.initial_rows, static_cast<int>(spec.columns.size()));
    grid->EnableEditing(true);
    grid->EnableGridLines(true);
    grid->EnableDragGridSize(false);
    grid->SetMargins(0, 0);

    for(int column = 0; column < static_cast<int>(spec.columns.size()); ++column)
    {
        const GridColumn& description = spec.columns[static_cast<size_t>(column)];
        grid->SetColLabelValue(column, description.label);
        if(description.width >= 0)
            grid->SetColSize(column, description.width);
    }

    grid->EnableDragColMove(true);
    grid->EnableDragColSize(true);
    grid->SetColLabelAlignment(wxALIGN_CENTER, wxALIGN_CENTER);

    grid->SetSelectionMode(spec.selection_mode);

    grid->EnableDragRowSize(true);
    grid->SetRowLabelAlignment(wxALIGN_CENTER, wxALIGN_CENTER);

    if(spec.default_cell_alignment)
        grid->SetDefaultCellAlignment(wxALIGN_LEFT, wxALIGN_TOP);

    if(spec.hide_row_labels)
        grid->HideRowLabels();
    else if(spec.row_label_width >= 0)
        grid->SetRowLabelSize(spec.row_label_width);

    if(spec.double_buffered)
        grid->GetGridWindow()->SetDoubleBuffered(true);

    return grid;
}

bool CopySelectedRowsToClipboard(wxGrid& grid, int column_count)
{
    const wxArrayInt rows = grid.GetSelectedRows();
    if(rows.empty() || column_count <= 0)
        return false;

    wxString text;
    for(const int row : rows)
    {
        for(int col = 0; col != column_count; col++)
        {
            text += grid.GetCellValue(row, col);
            text += '\t';
        }
        text += '\n';
    }

    /* The rows are non-empty, so the string ends in the newline this drops.
       wxString::Last() on an empty string would be undefined. */
    text.RemoveLast();

    if(!wxTheClipboard->Open())
        return false;

    wxTheClipboard->SetData(new wxTextDataObject(text));
    wxTheClipboard->Close();
    return true;
}
}
