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
}
