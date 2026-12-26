#include "setup_window.h"

#include "../game_app/import_platform.h"
#include "app_resource.h"
#include "windows_text.h"

#include <thread>
#include <utility>

namespace cse::game_app {
namespace {

constexpr wchar_t WindowTitle[] = L"Counter-Strike Extended";
constexpr auto CheckInterval = std::chrono::seconds(2);
// The first check normally ends sooner, so the window opens in its final state or not at all.
constexpr auto ShowDelay = std::chrono::milliseconds(1500);
constexpr auto PollInterval = std::chrono::milliseconds(5);
constexpr int ProgressRange = 1000;
// In dialog units. Wide enough for the usual paths.
constexpr UINT WindowWidth = 260;

} // namespace

SetupWindow::SetupWindow(SetupServices services, bool importAgain)
    : services_(std::move(services)), importAgain_(importAgain) {}

bool SetupWindow::Run() {
    StartCheck(true);
    const auto deadline = Clock::now() + ShowDelay;
    while (!task_->finished && Clock::now() < deadline) {
        std::this_thread::sleep_for(PollInterval);
    }
    PreparePage(SetupState::Checking, {});
    if (task_->finished) {
        Finish();
        if (closing_) {
            return play_;
        }
    }
    if (FAILED(TaskDialogIndirect(&page_, nullptr, nullptr, nullptr))) {
        MessageBoxW(nullptr, (title_ + L"\n\n" + content_).c_str(), WindowTitle, MB_OK | MB_ICONERROR);
        return false;
    }
    return play_;
}

HRESULT CALLBACK SetupWindow::Callback(HWND window, UINT message, WPARAM wParam, LPARAM, LONG_PTR data) {
    auto* const setup = reinterpret_cast<SetupWindow*>(data);
    if (message == TDN_DESTROYED) {
        setup->window_ = nullptr;
        return S_OK;
    }
    setup->window_ = window;
    return setup->OnMessage(message, wParam);
}

HRESULT SetupWindow::OnMessage(UINT message, WPARAM wParam) {
    switch (message) {
        case TDN_CREATED:
        case TDN_NAVIGATED:
            PageOpened();
            break;
        case TDN_TIMER:
            Tick();
            break;
        case TDN_BUTTON_CLICKED:
            return Click(static_cast<int>(wParam));
        default:
            break;
    }
    return S_OK;
}

// S_FALSE keeps the window open.
HRESULT SetupWindow::Click(int button) {
    if (closing_) {
        return task_ && task_->importing ? S_FALSE : S_OK;
    }
    if (button == PrimaryButton) {
        Primary();
    } else if (button == SecondaryButton) {
        Secondary();
    } else {
        // The close button, Escape or Cancel.
        Close(false);
    }
    return closing_ && !(task_ && task_->importing) ? S_OK : S_FALSE;
}

void SetupWindow::Primary() {
    switch (state_) {
        case SetupState::Found:
        case SetupState::Repair:
            StartImport(snapshot_.copy, "steam");
            break;
        case SetupState::ImportAgain:
            if (snapshot_.copy.state == CopyState::Installed) {
                StartImport(snapshot_.copy, "steam");
            } else {
                ChooseFolder();
            }
            break;
        case SetupState::NotInstalled:
            services_.open(InstallAddress);
            break;
        case SetupState::NoSteam:
            services_.open(SteamDownloadAddress);
            break;
        case SetupState::SteamNotRunning:
        case SetupState::SteamNotReady:
            services_.open(SteamAddress);
            break;
        case SetupState::NotOwned:
            services_.open(StoreAddress);
            break;
        case SetupState::AppDamaged:
            services_.open(DownloadAddress);
            break;
        case SetupState::Importing:
            task_->cancelled = true;
            SendMessageW(window_, TDM_ENABLE_BUTTON, PrimaryButton, FALSE);
            break;
        case SetupState::Failed:
            CheckAgain();
            break;
        case SetupState::Checking:
        case SetupState::Downloading:
            break;
    }
}

void SetupWindow::Secondary() {
    switch (state_) {
        case SetupState::ImportAgain:
            importAgain_ = false;
            CheckAgain();
            break;
        case SetupState::AppDamaged:
            Close(false);
            break;
        case SetupState::SteamNotReady:
        case SetupState::NotOwned:
            CheckAgain();
            break;
        default:
            ChooseFolder();
            break;
    }
}

void SetupWindow::Tick() {
    // The folder dialog keeps this window's timer running.
    if (choosing_) {
        return;
    }
    if (!task_) {
        if (IsWaiting(state_) && Clock::now() - lastCheck_ >= CheckInterval) {
            StartCheck(false);
        }
        return;
    }
    if (task_->finished) {
        Finish();
        return;
    }
    const std::uint64_t total = task_->totalBytes;
    if (task_->importing && total > 0) {
        const auto position = static_cast<WPARAM>(task_->doneBytes * ProgressRange / total);
        SendMessageW(window_, TDM_SET_PROGRESS_BAR_POS, position, 0);
    }
}

void SetupWindow::StartCheck(bool full) {
    const auto task = std::make_shared<Task>();
    task_ = task;
    std::thread([task, full, check = services_.check] {
        task->snapshot = check(full);
        task->finished = true;
    }).detach();
}

void SetupWindow::StartImport(const SteamCopy& copy, const std::string& sourceType) {
    const auto task = std::make_shared<Task>();
    task->importing = true;
    task_ = task;
    std::thread([task, copy, sourceType, check = services_.check, import = services_.import] {
        // Steam may have changed while the window was open. Nothing is copied without a license.
        task->snapshot = check(true);
        if (ConcernsGameData(task->snapshot.problem)) {
            task->result = import(copy, sourceType, [&task](const ImportProgress& progress) {
                task->doneBytes = progress.doneBytes;
                task->totalBytes = progress.totalBytes;
                return !task->cancelled;
            }, task->error);
        }
        task->finished = true;
    }).detach();
    Show(SetupState::Importing, {});
}

void SetupWindow::CheckAgain() {
    StartCheck(true);
    Show(SetupState::Checking, {});
}

void SetupWindow::ChooseFolder() {
    choosing_ = true;
    const std::filesystem::path folder = services_.chooseFolder(window_);
    choosing_ = false;
    if (folder.empty()) {
        return;
    }
    SteamCopy copy;
    copy.state = CopyState::Installed;
    copy.root = folder;
    StartImport(copy, "folder");
}

void SetupWindow::Finish() {
    const std::shared_ptr<Task> task = std::exchange(task_, nullptr);
    lastCheck_ = Clock::now();
    if (closing_) {
        // The player closed the window during the import, which has now stopped.
        SendMessageW(window_, TDM_CLICK_BUTTON, IDCANCEL, 0);
    } else if (task->importing) {
        FinishImport(*task);
    } else {
        Apply(task->snapshot);
    }
}

void SetupWindow::FinishImport(const Task& task) {
    if (!ConcernsGameData(task.snapshot.problem)) {
        Apply(task.snapshot);
    } else if (task.result == ImportResult::Done) {
        // The check that follows starts the game.
        importAgain_ = false;
        StartCheck(false);
        Show(SetupState::Checking, {});
    } else if (task.result == ImportResult::Cancelled) {
        CheckAgain();
    } else {
        Show(SetupState::Failed, Wide(task.error));
    }
}

void SetupWindow::Apply(const SetupSnapshot& snapshot) {
    snapshot_ = snapshot;
    if (snapshot.problem == Problem::None && !importAgain_) {
        Close(true);
        return;
    }
    const SetupState state = StateFor(snapshot.problem, snapshot.copy.state);
    if (state != state_) {
        Show(state, ImportDetail(snapshot));
    }
}

std::wstring SetupWindow::ImportDetail(const SetupSnapshot& snapshot) const {
    if (snapshot.importBytes == 0 || !ConcernsGameData(snapshot.problem)) {
        return {};
    }
    return Wide(Translate(TextId::ImportPlaces, {snapshot.copy.root.u8string(), services_.destination.u8string()})
        + "\n\n" + Translate(TextId::SpaceNeeded, {platform::FormatSize(snapshot.importBytes)}));
}

void SetupWindow::Show(SetupState state, const std::wstring& detail) {
    PreparePage(state, detail);
    if (window_) {
        SendMessageW(window_, TDM_NAVIGATE_PAGE, 0, reinterpret_cast<LPARAM>(&page_));
    }
}

void SetupWindow::PreparePage(SetupState state, const std::wstring& detail) {
    state_ = state;
    const SetupText text = TextFor(state);
    title_ = Wide(text.title);
    content_ = Wide(text.message);
    if (!detail.empty()) {
        content_ += (content_.empty() ? L"" : L"\n\n") + detail;
    }
    primary_ = Wide(text.primary);
    secondary_ = Wide(text.secondary);

    page_ = {};
    page_.cbSize = sizeof(page_);
    page_.hInstance = GetModuleHandleW(nullptr);
    page_.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_CALLBACK_TIMER | TDF_CAN_BE_MINIMIZED;
    if (state == SetupState::Importing) {
        page_.dwFlags |= TDF_SHOW_PROGRESS_BAR;
    } else if (state == SetupState::Checking || state == SetupState::Downloading) {
        page_.dwFlags |= TDF_SHOW_MARQUEE_PROGRESS_BAR;
    }
    page_.cxWidth = WindowWidth;
    page_.pszWindowTitle = WindowTitle;
    page_.pszMainIcon = MAKEINTRESOURCEW(IDI_APP);
    page_.pszMainInstruction = title_.c_str();
    page_.pszContent = content_.c_str();
    UINT count = 0;
    if (!primary_.empty()) {
        buttons_[count++] = {PrimaryButton, primary_.c_str()};
    }
    if (!secondary_.empty()) {
        buttons_[count++] = {SecondaryButton, secondary_.c_str()};
    }
    if (count == 0) {
        // The dialog would add OK. Its own Cancel is in the language of Windows.
        primary_ = Wide(Translate(TextId::Cancel));
        buttons_[count++] = {IDCANCEL, primary_.c_str()};
    }
    page_.cButtons = count;
    page_.pButtons = buttons_;
    page_.pfCallback = Callback;
    page_.lpCallbackData = reinterpret_cast<LONG_PTR>(this);
}

void SetupWindow::PageOpened() {
    if ((page_.dwFlags & TDF_SHOW_MARQUEE_PROGRESS_BAR) != 0) {
        SendMessageW(window_, TDM_SET_PROGRESS_BAR_MARQUEE, TRUE, 0);
    } else if ((page_.dwFlags & TDF_SHOW_PROGRESS_BAR) != 0) {
        SendMessageW(window_, TDM_SET_PROGRESS_BAR_RANGE, 0, MAKELPARAM(0, ProgressRange));
    }
}

void SetupWindow::Close(bool play) {
    closing_ = true;
    play_ = play;
    if (task_ && task_->importing) {
        task_->cancelled = true;
        SendMessageW(window_, TDM_ENABLE_BUTTON, PrimaryButton, FALSE);
    } else if (play && window_) {
        SendMessageW(window_, TDM_CLICK_BUTTON, IDCANCEL, 0);
    }
}

} // namespace cse::game_app
