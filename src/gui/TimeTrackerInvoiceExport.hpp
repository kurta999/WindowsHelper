#pragma once

#include "TimeTrackerBilling.hpp"

class wxString;
class wxWindow;

void ExportTimeTrackerInvoice(wxWindow* parent, const time_tracker_billing::IssuedInvoice& invoice,
    const wxString& executable_path);
