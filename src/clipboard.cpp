#include "bifrost/clipboard.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <poll.h>
#include <pthread.h>
#include <string>
#include <string_view>
#include <unistd.h>

#include <fcntl.h>
#include <wayland-client-protocol.h>

namespace bifrost {
namespace {

constexpr std::array<std::string_view, 3> textMimeTypes = {
    "text/plain;charset=utf-8",
    "text/plain",
    "UTF8_STRING",
};
constexpr size_t maximumClipboardBytes = 16 * 1024 * 1024;
constexpr auto clipboardReadTimeout = std::chrono::seconds{1};

bool writeAll(int fd, std::string_view value)
{
    sigset_t blockedSignals;
    sigemptyset(&blockedSignals);
    sigaddset(&blockedSignals, SIGPIPE);

    sigset_t previousSignals;
    if (pthread_sigmask(SIG_BLOCK, &blockedSignals, &previousSignals) != 0) {
        return false;
    }

    sigset_t pendingSignals;
    sigpending(&pendingSignals);
    const bool pipeSignalWasPending = sigismember(&pendingSignals, SIGPIPE) == 1;

    bool success = true;
    while (!value.empty()) {
        const ssize_t written = write(fd, value.data(), value.size());
        if (written > 0) {
            value.remove_prefix(static_cast<size_t>(written));
            continue;
        }
        if (written == -1 && errno == EINTR) {
            continue;
        }
        success = false;
        break;
    }

    if (!success && errno == EPIPE && !pipeSignalWasPending) {
        timespec timeout{};
        sigtimedwait(&blockedSignals, nullptr, &timeout);
    }
    pthread_sigmask(SIG_SETMASK, &previousSignals, nullptr);
    return success;
}

bool flushDisplay(wl_display* display, std::chrono::steady_clock::time_point deadline)
{
    while (wl_display_flush(display) == -1) {
        if (errno != EAGAIN) {
            return false;
        }
        const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
            deadline - std::chrono::steady_clock::now()
        );
        if (remaining <= std::chrono::milliseconds::zero()) {
            return false;
        }
        pollfd socket{
            .fd = wl_display_get_fd(display),
            .events = POLLOUT,
            .revents = 0,
        };
        if (poll(&socket, 1, static_cast<int>(remaining.count())) <= 0) {
            return false;
        }
    }
    return true;
}

std::optional<std::string> readPipe(int fd, std::chrono::steady_clock::time_point deadline)
{
    std::string value;
    std::array<char, 4096> buffer{};
    while (value.size() <= maximumClipboardBytes) {
        const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
            deadline - std::chrono::steady_clock::now()
        );
        if (remaining <= std::chrono::milliseconds::zero()) {
            return std::nullopt;
        }

        pollfd pipe{
            .fd = fd,
            .events = POLLIN,
            .revents = 0,
        };
        const int result = poll(&pipe, 1, static_cast<int>(remaining.count()));
        if (result == -1 && errno == EINTR) {
            continue;
        }
        if (result <= 0 || (pipe.revents & (POLLERR | POLLNVAL)) != 0) {
            return std::nullopt;
        }

        const ssize_t count = read(fd, buffer.data(), buffer.size());
        if (count == 0) {
            return value;
        }
        if (count == -1 && errno == EINTR) {
            continue;
        }
        if (count < 0) {
            return std::nullopt;
        }
        value.append(buffer.data(), static_cast<size_t>(count));
    }
    return std::nullopt;
}

} // namespace

Clipboard::~Clipboard()
{
    reset();
}

void Clipboard::bindManager(wl_registry* registry, uint32_t name, uint32_t version)
{
    if (manager_ != nullptr) {
        return;
    }
    manager_ = static_cast<wl_data_device_manager*>(wl_registry_bind(
        registry,
        name,
        &wl_data_device_manager_interface,
        std::min(version, 3u)
    ));
}

void Clipboard::initialize(wl_display* display, wl_seat* seat)
{
    display_ = display;
    if (manager_ == nullptr || seat == nullptr || device_ != nullptr) {
        return;
    }

    device_ = wl_data_device_manager_get_data_device(manager_, seat);
    static constexpr wl_data_device_listener listener = {
        deviceDataOffer,
        deviceEnter,
        deviceLeave,
        deviceMotion,
        deviceDrop,
        deviceSelection,
    };
    wl_data_device_add_listener(device_, &listener, this);
}

void Clipboard::reset()
{
    selectionOffer_ = nullptr;
    dragOffer_ = nullptr;
    while (!offerMimeTypes_.empty()) {
        destroyOffer(offerMimeTypes_.begin()->first);
    }
    activeSource_ = nullptr;
    while (!sourceText_.empty()) {
        destroySource(sourceText_.begin()->first);
    }
    if (device_ != nullptr) {
        if (wl_data_device_get_version(device_) >= WL_DATA_DEVICE_RELEASE_SINCE_VERSION) {
            wl_data_device_release(device_);
        } else {
            wl_data_device_destroy(device_);
        }
        device_ = nullptr;
    }
    if (manager_ != nullptr) {
        wl_data_device_manager_destroy(manager_);
        manager_ = nullptr;
    }
    display_ = nullptr;
}

bool Clipboard::setText(std::string_view text, uint32_t serial)
{
    if (manager_ == nullptr || device_ == nullptr || serial == 0) {
        return false;
    }

    wl_data_source* source = wl_data_device_manager_create_data_source(manager_);
    if (source == nullptr) {
        return false;
    }
    static constexpr wl_data_source_listener listener = {
        sourceTarget,
        sourceSend,
        sourceCancelled,
        sourceDropPerformed,
        sourceFinished,
        sourceAction,
    };
    wl_data_source_add_listener(source, &listener, this);
    for (const std::string_view mimeType : textMimeTypes) {
        wl_data_source_offer(source, mimeType.data());
    }

    sourceText_.emplace(source, text);
    activeSource_ = source;
    wl_data_device_set_selection(device_, source, serial);
    return true;
}

std::optional<std::string> Clipboard::text()
{
    if (activeSource_ != nullptr) {
        if (const auto source = sourceText_.find(activeSource_); source != sourceText_.end()) {
            return source->second;
        }
    }
    if (display_ == nullptr || selectionOffer_ == nullptr) {
        return std::nullopt;
    }
    const std::optional<std::string_view> mimeType = selectionMimeType();
    if (!mimeType.has_value()) {
        return std::nullopt;
    }

    int descriptors[2];
    if (pipe2(descriptors, O_CLOEXEC) == -1) {
        return std::nullopt;
    }
    wl_data_offer_receive(selectionOffer_, mimeType->data(), descriptors[1]);
    close(descriptors[1]);

    const auto deadline = std::chrono::steady_clock::now() + clipboardReadTimeout;
    if (!flushDisplay(display_, deadline)) {
        close(descriptors[0]);
        return std::nullopt;
    }
    std::optional<std::string> value = readPipe(descriptors[0], deadline);
    close(descriptors[0]);
    return value;
}

void Clipboard::offerMimeType(void* data, wl_data_offer* offer, const char* mimeType)
{
    auto* clipboard = static_cast<Clipboard*>(data);
    if (mimeType != nullptr) {
        clipboard->offerMimeTypes_[offer].emplace_back(mimeType);
    }
}

void Clipboard::offerSourceActions(void*, wl_data_offer*, uint32_t) {}
void Clipboard::offerAction(void*, wl_data_offer*, uint32_t) {}

void Clipboard::deviceDataOffer(void* data, wl_data_device*, wl_data_offer* offer)
{
    auto* clipboard = static_cast<Clipboard*>(data);
    clipboard->offerMimeTypes_.try_emplace(offer);
    static constexpr wl_data_offer_listener listener = {
        offerMimeType,
        offerSourceActions,
        offerAction,
    };
    wl_data_offer_add_listener(offer, &listener, clipboard);
}

void Clipboard::deviceEnter(
    void* data,
    wl_data_device*,
    uint32_t serial,
    wl_surface*,
    wl_fixed_t,
    wl_fixed_t,
    wl_data_offer* offer
)
{
    auto* clipboard = static_cast<Clipboard*>(data);
    clipboard->dragOffer_ = offer;
    if (offer != nullptr) {
        wl_data_offer_accept(offer, serial, nullptr);
    }
}

void Clipboard::deviceLeave(void* data, wl_data_device*)
{
    auto* clipboard = static_cast<Clipboard*>(data);
    if (clipboard->dragOffer_ != clipboard->selectionOffer_) {
        clipboard->destroyOffer(clipboard->dragOffer_);
    }
    clipboard->dragOffer_ = nullptr;
}

void Clipboard::deviceMotion(void*, wl_data_device*, uint32_t, wl_fixed_t, wl_fixed_t) {}
void Clipboard::deviceDrop(void*, wl_data_device*) {}

void Clipboard::deviceSelection(void* data, wl_data_device*, wl_data_offer* offer)
{
    auto* clipboard = static_cast<Clipboard*>(data);
    if (clipboard->selectionOffer_ != offer) {
        clipboard->destroyOffer(clipboard->selectionOffer_);
        clipboard->selectionOffer_ = offer;
    }
}

void Clipboard::sourceTarget(void*, wl_data_source*, const char*) {}

void Clipboard::sourceSend(void* data, wl_data_source* source, const char*, int32_t fd)
{
    auto* clipboard = static_cast<Clipboard*>(data);
    if (const auto text = clipboard->sourceText_.find(source); text != clipboard->sourceText_.end()) {
        writeAll(fd, text->second);
    }
    close(fd);
}

void Clipboard::sourceCancelled(void* data, wl_data_source* source)
{
    static_cast<Clipboard*>(data)->destroySource(source);
}

void Clipboard::sourceDropPerformed(void*, wl_data_source*) {}
void Clipboard::sourceFinished(void*, wl_data_source*) {}
void Clipboard::sourceAction(void*, wl_data_source*, uint32_t) {}

void Clipboard::destroyOffer(wl_data_offer* offer)
{
    if (offer == nullptr) {
        return;
    }
    offerMimeTypes_.erase(offer);
    wl_data_offer_destroy(offer);
}

void Clipboard::destroySource(wl_data_source* source)
{
    if (source == nullptr) {
        return;
    }
    if (activeSource_ == source) {
        activeSource_ = nullptr;
    }
    sourceText_.erase(source);
    wl_data_source_destroy(source);
}

std::optional<std::string_view> Clipboard::selectionMimeType() const
{
    const auto offered = offerMimeTypes_.find(selectionOffer_);
    if (offered == offerMimeTypes_.end()) {
        return std::nullopt;
    }
    for (const std::string_view preferred : textMimeTypes) {
        if (std::ranges::find(offered->second, preferred) != offered->second.end()) {
            return preferred;
        }
    }
    return std::nullopt;
}

} // namespace bifrost
