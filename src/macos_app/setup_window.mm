#import "setup_window.h"

#include <atomic>
#include <memory>

using namespace cse::macos_app;

namespace {

constexpr CGFloat WindowWidth = 520;
constexpr CGFloat Margin = 24;
constexpr CGFloat IconSize = 64;
constexpr CGFloat IconGap = 18;
constexpr CGFloat TextGap = 8;
constexpr CGFloat ButtonGap = 20;
constexpr CGFloat TitleSize = 17;
constexpr NSTimeInterval CheckInterval = 2;
constexpr NSTimeInterval ShowDelay = 1;

NSString* const InstallAddress = @"steam://install/10";
NSString* const StoreAddress = @"steam://store/10";
NSString* const SteamAddress = @"steam://open/main";
NSString* const SteamDownloadAddress = @"https://store.steampowered.com/about/";
NSString* const DownloadAddress = @"https://github.com/baarsik/CounterStrikeExtended/releases";

// States that continue by themselves when the player fixes something elsewhere.
bool IsWaiting(SetupState state) {
    switch (state) {
        case SetupState::NotInstalled:
        case SetupState::Downloading:
        case SetupState::NoSteam:
        case SetupState::SteamNotRunning:
        case SetupState::SteamNotReady:
        case SetupState::NotOwned:
            return true;
        default:
            return false;
    }
}

bool ConcernsGameData(Problem problem) {
    return problem == Problem::None || problem == Problem::GameDataMissing || problem == Problem::GameDataDamaged;
}

NSTextField* WrappingLabel(NSFont* font, NSColor* color) {
    NSTextField* label = [NSTextField wrappingLabelWithString:@""];
    label.font = font;
    label.textColor = color;
    label.selectable = NO;
    label.preferredMaxLayoutWidth = WindowWidth - 2 * Margin - IconSize - IconGap;
    return label;
}

} // namespace

@implementation CSESetupWindow {
    SetupServices _services;
    BOOL _importAgain;
    BOOL _checking;
    BOOL _launching;
    SetupSnapshot _snapshot;
    NSTextField* _detailLabel;
    NSProgressIndicator* _progress;
    NSTimer* _timer;
    std::shared_ptr<std::atomic<bool>> _cancelled;
    void (^_whenStopped)(void);
}

- (instancetype)initWithServices:(SetupServices)services importAgain:(BOOL)importAgain {
    self = [super init];
    if (self) {
        _services = std::move(services);
        _importAgain = importAgain;
        [self buildWindow];
        [self showState:SetupState::Checking detail:nil];
    }
    return self;
}

- (void)buildWindow {
    _window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, WindowWidth, WindowWidth / 2)
                                          styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable
                                            backing:NSBackingStoreBuffered
                                              defer:NO];
    _window.title = @"Counter-Strike Extended";
    _window.releasedWhenClosed = NO;
    _window.delegate = self;

    NSImageView* icon = [NSImageView imageViewWithImage:NSApp.applicationIconImage];
    icon.imageScaling = NSImageScaleProportionallyUpOrDown;
    icon.accessibilityElement = NO;
    _titleLabel = WrappingLabel([NSFont systemFontOfSize:TitleSize weight:NSFontWeightSemibold], NSColor.labelColor);
    _messageLabel = WrappingLabel([NSFont systemFontOfSize:NSFont.systemFontSize], NSColor.labelColor);
    _detailLabel = WrappingLabel([NSFont systemFontOfSize:NSFont.smallSystemFontSize], NSColor.secondaryLabelColor);
    _progress = [[NSProgressIndicator alloc] init];
    _progress.minValue = 0;
    _progress.maxValue = 1;
    _progress.accessibilityLabel = @"Import progress";

    NSStackView* text = [NSStackView stackViewWithViews:@[ _titleLabel, _messageLabel, _progress, _detailLabel ]];
    text.orientation = NSUserInterfaceLayoutOrientationVertical;
    text.alignment = NSLayoutAttributeLeading;
    text.spacing = TextGap;

    _primaryButton = [NSButton buttonWithTitle:@"" target:self action:@selector(primary:)];
    _primaryButton.keyEquivalent = @"\r";
    _secondaryButton = [NSButton buttonWithTitle:@"" target:self action:@selector(secondary:)];
    NSStackView* buttons = [NSStackView stackViewWithViews:@[ _secondaryButton, _primaryButton ]];

    NSView* content = _window.contentView;
    for (NSView* view in @[ icon, text, buttons ]) {
        view.translatesAutoresizingMaskIntoConstraints = NO;
        [content addSubview:view];
    }
    [NSLayoutConstraint activateConstraints:@[
        [content.widthAnchor constraintEqualToConstant:WindowWidth],
        [icon.leadingAnchor constraintEqualToAnchor:content.leadingAnchor constant:Margin],
        [icon.topAnchor constraintEqualToAnchor:content.topAnchor constant:Margin],
        [icon.widthAnchor constraintEqualToConstant:IconSize],
        [icon.heightAnchor constraintEqualToConstant:IconSize],
        [text.leadingAnchor constraintEqualToAnchor:icon.trailingAnchor constant:IconGap],
        [text.trailingAnchor constraintEqualToAnchor:content.trailingAnchor constant:-Margin],
        [text.topAnchor constraintEqualToAnchor:content.topAnchor constant:Margin],
        [_progress.widthAnchor constraintEqualToAnchor:text.widthAnchor],
        [buttons.topAnchor constraintGreaterThanOrEqualToAnchor:text.bottomAnchor constant:ButtonGap],
        [buttons.topAnchor constraintGreaterThanOrEqualToAnchor:icon.bottomAnchor constant:ButtonGap],
        [buttons.trailingAnchor constraintEqualToAnchor:content.trailingAnchor constant:-Margin],
        [buttons.bottomAnchor constraintEqualToAnchor:content.bottomAnchor constant:-Margin],
    ]];
}

- (void)start {
    __weak CSESetupWindow* weakSelf = self;
    // The first check normally ends sooner, so the window opens in its final state.
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, static_cast<int64_t>(ShowDelay * NSEC_PER_SEC)),
        dispatch_get_main_queue(), ^{
            [weakSelf present];
        });
    _timer = [NSTimer scheduledTimerWithTimeInterval:CheckInterval
                                             repeats:YES
                                               block:^(NSTimer*) {
                                                   CSESetupWindow* window = weakSelf;
                                                   if (window && IsWaiting(window.state)) {
                                                       [window refresh];
                                                   }
                                               }];
    [self refresh];
}

- (void)present {
    if (_window.visible || _launching) {
        return;
    }
    [_window center];
    [_window makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
}

- (void)showState:(SetupState)state detail:(NSString*)detail {
    _state = state;
    const SetupText text = TextFor(state);
    _titleLabel.stringValue = @(text.title);
    _messageLabel.stringValue = @(text.message);
    _messageLabel.hidden = text.message[0] == '\0';
    _detailLabel.stringValue = detail ? detail : @"";
    _detailLabel.hidden = detail.length == 0;
    _detailLabel.textColor = state == SetupState::Failed ? NSColor.labelColor : NSColor.secondaryLabelColor;
    _primaryButton.title = @(text.primary);
    _primaryButton.hidden = text.primary[0] == '\0';
    _primaryButton.enabled = YES;
    _secondaryButton.title = @(text.secondary);
    _secondaryButton.hidden = text.secondary[0] == '\0';
    const BOOL busy = state == SetupState::Checking || state == SetupState::Importing
        || state == SetupState::Downloading;
    _progress.hidden = !busy;
    _progress.indeterminate = state != SetupState::Importing;
    _progress.doubleValue = 0;
    if (busy && _progress.indeterminate) {
        [_progress startAnimation:nil];
    } else {
        [_progress stopAnimation:nil];
    }
    // Escape cancels an import; Return must not.
    _primaryButton.keyEquivalent = state == SetupState::Importing ? @"\033" : @"\r";
    [self fitWindow];
}

- (void)fitWindow {
    [_window.contentView layoutSubtreeIfNeeded];
    const NSRect frame = [_window frameRectForContentRect:{NSZeroPoint, _window.contentView.fittingSize}];
    NSRect target = _window.frame;
    target.origin.y += NSHeight(target) - NSHeight(frame);
    target.size = frame.size;
    [_window setFrame:target display:YES];
}

- (void)refresh {
    if (_checking || _state == SetupState::Importing || _launching) {
        return;
    }
    _checking = YES;
    const auto check = _services.check;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        const SetupSnapshot snapshot = check(false);
        dispatch_async(dispatch_get_main_queue(), ^{
            self->_checking = NO;
            if (self->_state != SetupState::Importing && !self->_launching) {
                [self apply:snapshot];
            }
        });
    });
}

- (void)apply:(const SetupSnapshot&)snapshot {
    _snapshot = snapshot;
    if (snapshot.problem == Problem::None && !_importAgain) {
        [self launch];
        return;
    }
    const SetupState state = StateFor(snapshot.problem, snapshot.copy.state);
    if (state != _state) {
        NSString* detail = nil;
        if (snapshot.importBytes > 0 && ConcernsGameData(snapshot.problem)) {
            NSString* size = [NSByteCountFormatter stringFromByteCount:static_cast<long long>(snapshot.importBytes)
                                                            countStyle:NSByteCountFormatterCountStyleFile];
            detail = [NSString stringWithFormat:@"Needs up to %@ of disk space.", size];
        }
        [self showState:state detail:detail];
    }
    [self present];
}

- (void)launch {
    _launching = YES;
    _primaryButton.enabled = NO;
    _services.launchGame(^(NSError* error) {
        if (error) {
            self->_launching = NO;
            [self showState:SetupState::Failed detail:error.localizedDescription];
            self->_titleLabel.stringValue = @"The game could not be started";
            [self present];
        } else {
            self->_services.quit();
        }
    });
}

- (void)primary:(id)sender {
    switch (_state) {
        case SetupState::Found:
        case SetupState::Repair:
            [self importFrom:_snapshot.copy type:"steam"];
            break;
        case SetupState::ImportAgain:
            if (_snapshot.copy.state == CopyState::Installed) {
                [self importFrom:_snapshot.copy type:"steam"];
            } else {
                [self chooseFolder];
            }
            break;
        case SetupState::NotInstalled:
            _services.open(InstallAddress);
            break;
        case SetupState::NoSteam:
            _services.open(SteamDownloadAddress);
            break;
        case SetupState::SteamNotRunning:
        case SetupState::SteamNotReady:
            _services.open(SteamAddress);
            break;
        case SetupState::NotOwned:
            _services.open(StoreAddress);
            break;
        case SetupState::AppDamaged:
            _services.open(DownloadAddress);
            break;
        case SetupState::Importing:
            *_cancelled = true;
            _primaryButton.enabled = NO;
            break;
        case SetupState::Failed:
            [self checkAgain];
            break;
        case SetupState::Checking:
        case SetupState::Downloading:
            break;
    }
}

- (void)secondary:(id)sender {
    switch (_state) {
        case SetupState::ImportAgain:
            [self launch];
            break;
        case SetupState::AppDamaged:
            _services.quit();
            break;
        case SetupState::SteamNotReady:
        case SetupState::NotOwned:
            [self checkAgain];
            break;
        default:
            [self chooseFolder];
            break;
    }
}

- (void)checkAgain {
    [self showState:SetupState::Checking detail:nil];
    [self refresh];
}

- (void)chooseFolder {
    NSURL* url = _services.chooseFolder();
    if (!url) {
        return;
    }
    SteamCopy copy;
    copy.state = CopyState::Installed;
    copy.root = url.fileSystemRepresentation;
    [self importFrom:copy type:"folder"];
}

- (void)importFrom:(SteamCopy)copy type:(std::string)type {
    [self showState:SetupState::Importing detail:nil];
    _cancelled = std::make_shared<std::atomic<bool>>(false);
    const auto cancelled = _cancelled;
    const auto services = _services;
    __weak CSESetupWindow* weakSelf = self;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        // Steam may have changed while the window was open. Nothing is copied without a license.
        const SetupSnapshot snapshot = services.check(true);
        ImportResult result = ImportResult::Cancelled;
        std::string error;
        if (ConcernsGameData(snapshot.problem)) {
            CFAbsoluteTime shown = 0;
            result = services.import(copy, type, [&](const ImportProgress& progress) {
                constexpr CFTimeInterval DisplayInterval = 0.05;
                const CFAbsoluteTime now = CFAbsoluteTimeGetCurrent();
                if (now - shown >= DisplayInterval && progress.totalBytes > 0) {
                    shown = now;
                    const double fraction = static_cast<double>(progress.doneBytes) / progress.totalBytes;
                    dispatch_async(dispatch_get_main_queue(), ^{
                        [weakSelf showProgress:fraction];
                    });
                }
                return !*cancelled;
            }, error);
        }
        NSString* message = @(error.c_str());
        dispatch_async(dispatch_get_main_queue(), ^{
            [self finishedImport:result message:message snapshot:snapshot];
        });
    });
}

- (void)showProgress:(double)fraction {
    if (_state == SetupState::Importing) {
        _progress.doubleValue = fraction;
    }
}

- (void)finishedImport:(ImportResult)result message:(NSString*)message snapshot:(const SetupSnapshot&)snapshot {
    _state = SetupState::Checking;
    if (_whenStopped) {
        _whenStopped();
        return;
    }
    if (!ConcernsGameData(snapshot.problem)) {
        [self apply:snapshot];
    } else if (result == ImportResult::Done) {
        [self launch];
    } else if (result == ImportResult::Cancelled) {
        [self checkAgain];
    } else {
        [self showState:SetupState::Failed detail:message];
    }
}

- (void)stopThen:(void (^)(void))finished {
    [_timer invalidate];
    if (_state != SetupState::Importing) {
        finished();
        return;
    }
    _whenStopped = [finished copy];
    *_cancelled = true;
    _primaryButton.enabled = NO;
}

- (BOOL)windowShouldClose:(NSWindow*)sender {
    _services.quit();
    return NO;
}

@end
