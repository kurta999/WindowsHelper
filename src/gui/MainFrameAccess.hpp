#pragma once

class MyFrame;

// !\brief The main frame, or nullptr when it is not the current top window.
//
// Panels used to write ((MyFrame*)(wxGetApp().GetTopWindow())) inline. That is
// a C-style downcast with no check: while a dialog is up, or once the frame has
// been destroyed on the way out, GetTopWindow() is something else and every use
// of the result is undefined behaviour. The checked cast lives here so there is
// one place to get it right.
[[nodiscard]] MyFrame* TryGetMainFrame() noexcept;
