#include "../../../src/cstrike/cl_dll/server_form_session.h"

#include <cassert>
#include <string>

using namespace cse::forms;

std::string Offer(unsigned id, AssetKind kind, std::string_view bytes, std::string_view name, const Nonce& nonce) {
    std::string packet{static_cast<char>(Op::Offer), static_cast<char>(id), static_cast<char>(kind),
        static_cast<char>(bytes.size()), static_cast<char>(bytes.size() >> 8)};
    const auto digest = Hash(bytes);
    const auto proof = kind == AssetKind::PersistentImage ? MakeProof(nonce, bytes) : Digest{};
    packet.append(reinterpret_cast<const char*>(digest.data()), digest.size());
    packet.append(reinterpret_cast<const char*>(proof.data()), proof.size());
    packet.append(name);
    return packet;
}

std::string Chunk(unsigned id, unsigned offset, std::string_view bytes) {
    std::string packet{static_cast<char>(Op::Chunk), static_cast<char>(id), static_cast<char>(offset),
        static_cast<char>(offset >> 8)};
    packet.append(bytes);
    return packet;
}

int main() {
    using Time = Presentation::Time;
    using namespace std::chrono_literals;
    Presentation ui;
    const Time start{};
    assert(ui.Queue({1, 1}, start) == QueueResult::Queued);
    assert(ui.TakeReady(start).token == 1);
    assert(ui.Queue({2, 2}, start + 50ms) == QueueResult::Queued);
    assert(!ui.TakeReady(start + 100ms).token);
    assert(ui.Queue({3, 3}, start + 150ms) == QueueResult::Queued);
    assert(ui.TakeReady(start + 250ms).token == 3);
    assert(ui.Queue({2, 2}, start + 300ms) == QueueResult::Ignored);
    ui.Dismiss(start + 400ms);
    // A show inside the quiet period is reported as suppressed so the client can close it on the server.
    assert(ui.Queue({4, 1}, start + 450ms) == QueueResult::Suppressed);
    assert(ui.Queue({4, 1}, start + 460ms) == QueueResult::Ignored);
    assert(!ui.TakeReady(start + 1300ms).token);
    assert(ui.Queue({5, 1}, start + 1149ms) == QueueResult::Suppressed);
    assert(ui.Queue({6, 1}, start + 1150ms) == QueueResult::Queued);
    ui.Cancel(6);
    assert(!ui.TakeReady(start + 1300ms).token);
    ui.Dismiss(start + 1400ms);
    assert(ui.Queue({7, 1, 42}, start + 1500ms) == QueueResult::Queued);
    assert(ui.TakeReady(start + 1500ms).menuRequest == 42);

    Session session;
    Nonce nonce{};
    constexpr std::string_view menu = R"(<Window Width="640" Height="400" Title="Shop"><StackPanel>)"
        R"(<Button Content="Buy"/><Image Source="icon"/></StackPanel></Window>)";
    const std::string image("\1\0\1\0\xff\xff\0\xff", 8);
    assert(session.Receive(Offer(1, AssetKind::Xaml, menu, "shop", nonce)).status == AssetStatus::Ignored);
    session.Begin(nonce, {}, "127.0.0.1:27015");
    assert(session.Receive(Offer(1, AssetKind::Xaml, menu, "shop", nonce)).status == AssetStatus::Need);
    assert(!session.FindForm(1));
    assert(session.Receive(Offer(1, AssetKind::Image, image, "icon", nonce)).status == AssetStatus::Ignored);
    assert(session.Receive(Offer(9, AssetKind::Image, image, "../icon", nonce)).status == AssetStatus::Reject);
    assert(session.Receive(Chunk(1, 0, menu.substr(0, 24))).status == AssetStatus::Ignored);
    assert(session.Receive(Chunk(1, 24, menu.substr(24))).status == AssetStatus::Ready);
    assert(!session.FindForm(1));
    assert(session.Receive(Offer(2, AssetKind::Image, image, "icon", nonce)).status == AssetStatus::Need);
    assert(session.Receive(Chunk(2, 0, image)).status == AssetStatus::Ready);
    assert(session.FindForm(1) && session.FindImage("icon"));
    const std::string stockMenus{static_cast<char>(Op::MenuBindings), 1, 2, 0, 33, 0};
    assert(session.ReceiveMenuBindings(stockMenus));
    assert(session.MenuForm(StockMenu::Team) == 1);
    assert(!session.MenuForm(StockMenu::TerroristClass) && !session.MenuForm(StockMenu::Buy));
    assert(session.Receive(Offer(3, AssetKind::Xaml, menu, "shop", nonce)).status == AssetStatus::Reject);
    assert(session.Receive(Offer(4, AssetKind::Xaml, menu, "../config", nonce)).status == AssetStatus::Reject);
    assert(session.Receive(Offer(5, AssetKind::Xaml, menu, "fresh", nonce)).status == AssetStatus::Need);
    assert(session.Receive(Chunk(5, 1, menu)).status == AssetStatus::Reject);
    assert(!session.FindForm(5));
    assert(session.Receive(Offer(6, AssetKind::Xaml, menu, "corrupt", nonce)).status == AssetStatus::Need);
    auto altered = std::string(menu);
    altered[15] = 'B';
    assert(session.Receive(Chunk(6, 0, altered)).status == AssetStatus::Reject);
    assert(!session.FindForm(6));
    // The retired layout kind and a correctly hashed document outside the schema both fail closed.
    constexpr auto legacyFormKind = static_cast<AssetKind>(1);
    assert(session.Receive(Offer(7, legacyFormKind, menu, "legacy", nonce)).status == AssetStatus::Reject);
    constexpr std::string_view unsupported = R"(<Window Width="640" Height="400" Title="Shop">
        <Button Content="Buy" Click="Open"/></Window>)";
    assert(session.Receive(Offer(8, AssetKind::Xaml, unsupported, "unsupported", nonce)).status == AssetStatus::Need);
    assert(session.Receive(Chunk(8, 0, unsupported)).status == AssetStatus::Reject);
    assert(!session.FindForm(8));
    session.Reset();
    assert(!session.Active() && !session.FindForm(1) && !session.FindImage("icon"));
    assert(session.Receive(Chunk(2, 0, image)).status == AssetStatus::Ignored);
    session.Begin(nonce, {}, "127.0.0.1:27016");
    assert(!session.FindForm(1) && !session.FindImage("icon"));
    assert(session.Receive(Chunk(2, 0, image)).status == AssetStatus::Ignored);
}
