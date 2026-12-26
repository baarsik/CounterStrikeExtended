#pragma once

#include "../game_app/launch_state.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <windows.h>

#include <commctrl.h>

namespace cse::game_app {

// Everything outside the window. Tests replace these with stand-ins.
struct SetupServices {
    // Runs the launch checks on a background thread. A full check also asks
    // Steam again when it already confirmed the license.
    std::function<SetupSnapshot(bool full)> check;
    // Imports on a background thread. The source type is "steam" or "folder".
    std::function<ImportResult(const SteamCopy& copy, const std::string& sourceType,
        const std::function<bool(const ImportProgress&)>& keepGoing, std::string& error)> import;
    std::function<void(const char* address)> open;
    // Empty when the player cancels.
    std::function<std::filesystem::path(HWND owner)> chooseFolder;
    // Shown to the player as the place the game files are copied to.
    std::filesystem::path destination;
};

enum SetupButton {
    PrimaryButton = 100,
    SecondaryButton = 101,
};

// Checks everything the game needs and explains in a task dialog what is missing.
class SetupWindow {
public:
    SetupWindow(SetupServices services, bool importAgain);

    // Returns true when the game may start. Without a problem no window opens.
    bool Run();

    // For tests, from any thread.
    HWND Handle() const {
        return window_;
    }

    SetupState State() const {
        return state_;
    }

private:
    using Clock = std::chrono::steady_clock;

    // Shared with the background thread, which may outlive the window.
    struct Task {
        bool importing = false;
        std::atomic<bool> cancelled{false};
        std::atomic<std::uint64_t> doneBytes{0};
        std::atomic<std::uint64_t> totalBytes{0};
        // Set last. The results below may be read afterwards.
        std::atomic<bool> finished{false};
        SetupSnapshot snapshot;
        ImportResult result = ImportResult::Cancelled;
        std::string error;
    };

    static HRESULT CALLBACK Callback(HWND window, UINT message, WPARAM wParam, LPARAM lParam, LONG_PTR data);

    HRESULT OnMessage(UINT message, WPARAM wParam);
    HRESULT Click(int button);
    void Primary();
    void Secondary();
    void Tick();
    void StartCheck(bool full);
    void StartImport(const SteamCopy& copy, const std::string& sourceType);
    void CheckAgain();
    void ChooseFolder();
    void Finish();
    void FinishImport(const Task& task);
    void Apply(const SetupSnapshot& snapshot);
    void Show(SetupState state, const std::wstring& detail);
    void PreparePage(SetupState state, const std::wstring& detail);
    void PageOpened();
    void Close(bool play);
    std::wstring ImportDetail(const SetupSnapshot& snapshot) const;

    SetupServices services_;
    bool importAgain_;
    bool choosing_ = false;
    bool closing_ = false;
    bool play_ = false;
    std::atomic<HWND> window_{nullptr};
    std::atomic<SetupState> state_{SetupState::Checking};
    SetupSnapshot snapshot_;
    std::shared_ptr<Task> task_;
    Clock::time_point lastCheck_;

    // The dialog keeps pointers to these while a page is open.
    TASKDIALOGCONFIG page_{};
    TASKDIALOG_BUTTON buttons_[2]{};
    std::wstring title_;
    std::wstring content_;
    std::wstring primary_;
    std::wstring secondary_;
};

} // namespace cse::game_app
