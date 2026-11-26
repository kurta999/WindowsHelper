#pragma once

#include "TimeTrackerBilling.hpp"

class wxWindow;

void ExportTimeTrackerInvoice(wxWindow* parent, const time_tracker_billing::IssuedInvoice& invoice);
