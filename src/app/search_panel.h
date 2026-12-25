#pragma once
// The search panel (ADR-021): Win+S opens a field in the middle of the screen; apps, files, sums and the weather below it.
// Lives on the UI thread with its own small device and a Windows.UI.Composition tree (blurred glass, any corner radius).
// Window, device and search threads exist while the option is on, so it opens at once; hidden, nothing of it runs.
#include <windows.h>

#include <functional>
#include <memory>

namespace mc {

class SearchPanel {
public:
    SearchPanel();
    ~SearchPanel();
    SearchPanel(const SearchPanel&) = delete;
    SearchPanel& operator=(const SearchPanel&) = delete;

    // on: gets ready; off: frees everything. onClosed: hidden again. onOpenPrevious: "open prev" was chosen (ADR-022).
    void configure(HINSTANCE inst, bool on, std::function<void()> onClosed, std::function<void()> onOpenPrevious);
    void toggle();
    void hide();
    bool visible() const;
    bool ready() const { return impl_ != nullptr; }  // false: off, or it could not be made

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace mc
