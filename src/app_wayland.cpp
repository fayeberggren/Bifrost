#include "bifrost/app.hpp"

#include "bifrost/config.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <memory>
#include <poll.h>
#include <stdexcept>
#include <sys/mman.h>
#include <unistd.h>

#include <linux/input-event-codes.h>
#include <wayland-client-protocol.h>

namespace bifrost {
namespace {

struct WlRegionDeleter {
    void operator()(wl_region* region) const
    {
        if (region != nullptr) {
            wl_region_destroy(region);
        }
    }
};

using WlRegionPtr = std::unique_ptr<wl_region, WlRegionDeleter>;

class MappedMemory {
public:
    MappedMemory(void* data, size_t size)
        : data_(data),
          size_(size)
    {
    }

    MappedMemory(const MappedMemory&) = delete;
    MappedMemory& operator=(const MappedMemory&) = delete;

    ~MappedMemory()
    {
        if (valid()) {
            munmap(data_, size_);
        }
    }

    [[nodiscard]] bool valid() const
    {
        return data_ != MAP_FAILED;
    }

    [[nodiscard]] const char* data() const
    {
        return static_cast<const char*>(data_);
    }

private:
    void* data_ = MAP_FAILED;
    size_t size_ = 0;
};

} // namespace

void App::registryGlobal(void* data, wl_registry* registry, uint32_t name, const char* interface, uint32_t version)
{
    auto* app = static_cast<App*>(data);
    if (std::strcmp(interface, wl_compositor_interface.name) == 0) {
        app->compositor = static_cast<wl_compositor*>(wl_registry_bind(
            registry,
            name,
            &wl_compositor_interface,
            std::min(version, 4u)
        ));
    } else if (std::strcmp(interface, wl_seat_interface.name) == 0) {
        app->seat = static_cast<wl_seat*>(wl_registry_bind(registry, name, &wl_seat_interface, std::min(version, 9u)));
    } else if (std::strcmp(interface, wl_data_device_manager_interface.name) == 0) {
        app->clipboard.bindManager(registry, name, version);
    } else if (std::strcmp(interface, zwlr_layer_shell_v1_interface.name) == 0) {
        app->layerShell = static_cast<zwlr_layer_shell_v1*>(wl_registry_bind(
            registry,
            name,
            &zwlr_layer_shell_v1_interface,
            std::min(version, 5u)
        ));
    }
}

void App::registryGlobalRemove(void*, wl_registry*, uint32_t) {}

void App::layerSurfaceConfigure(
    void* data,
    zwlr_layer_surface_v1* surface,
    uint32_t serial,
    uint32_t width,
    uint32_t height
)
{
    auto* app = static_cast<App*>(data);
    zwlr_layer_surface_v1_ack_configure(surface, serial);

    const uint32_t nextWidth = width == 0 ? defaultWindowWidth : width;
    const uint32_t nextHeight = height == 0 ? defaultWindowHeight : height;
    if (nextWidth != app->surfaceWidth || nextHeight != app->surfaceHeight) {
        app->surfaceWidth = nextWidth;
        app->surfaceHeight = nextHeight;
        app->framebufferResized = app->configured;
    }
    app->setInputRegion();
    app->configured = true;
}

void App::layerSurfaceClosed(void* data, zwlr_layer_surface_v1*)
{
    static_cast<App*>(data)->running = false;
}

void App::frameDone(void* data, wl_callback* callback, uint32_t)
{
    auto* app = static_cast<App*>(data);
    if (app->frameCallback == callback) {
        app->frameCallback = nullptr;
        app->frameReady = true;
    }
    wl_callback_destroy(callback);
}

void App::keyboardKeymap(void* data, wl_keyboard*, uint32_t format, int32_t fd, uint32_t size)
{
    auto* app = static_cast<App*>(data);
    if (format != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) {
        close(fd);
        return;
    }

    MappedMemory map(mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0), size);
    close(fd);
    if (!map.valid()) {
        return;
    }

    if (app->xkbContext == nullptr) {
        app->xkbContext = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    }
    if (app->xkbContext == nullptr) {
        return;
    }

    xkb_keymap* keymap = xkb_keymap_new_from_string(
        app->xkbContext,
        map.data(),
        XKB_KEYMAP_FORMAT_TEXT_V1,
        XKB_KEYMAP_COMPILE_NO_FLAGS
    );
    if (keymap == nullptr) {
        return;
    }

    xkb_state* xkbState = xkb_state_new(keymap);
    if (xkbState == nullptr) {
        xkb_keymap_unref(keymap);
        return;
    }

    if (app->xkbState != nullptr) {
        xkb_state_unref(app->xkbState);
    }
    if (app->xkbKeymap != nullptr) {
        xkb_keymap_unref(app->xkbKeymap);
    }
    app->xkbKeymap = keymap;
    app->xkbState = xkbState;
}

void App::keyboardEnter(void*, wl_keyboard*, uint32_t, wl_surface*, wl_array*) {}
void App::keyboardLeave(void* data, wl_keyboard*, uint32_t, wl_surface*)
{
    static_cast<App*>(data)->stopKeyRepeat();
}

void App::keyboardKey(void* data, wl_keyboard*, uint32_t serial, uint32_t, uint32_t key, uint32_t state)
{
    auto* app = static_cast<App*>(data);

    if (app->closing) {
        app->stopKeyRepeat(key);
        return;
    }

    if (state == WL_KEYBOARD_KEY_STATE_RELEASED) {
        app->handleKeyboardRepeat();
        app->stopKeyRepeat(key);
        return;
    }

    if (state != WL_KEYBOARD_KEY_STATE_PRESSED) {
        return;
    }

    app->lastInputSerial = serial;
    const bool handled = app->handleKey(key, true);
    if (handled) {
        app->beginKeyRepeat(key);
    } else {
        app->stopKeyRepeat();
    }
}

void App::keyboardModifiers(
    void* data,
    wl_keyboard*,
    uint32_t,
    uint32_t modsDepressed,
    uint32_t modsLatched,
    uint32_t modsLocked,
    uint32_t group
)
{
    auto* app = static_cast<App*>(data);
    if (app->xkbState != nullptr) {
        xkb_state_update_mask(app->xkbState, modsDepressed, modsLatched, modsLocked, 0, 0, group);
    }
}
void App::keyboardRepeatInfo(void* data, wl_keyboard*, int32_t rate, int32_t delay)
{
    auto* app = static_cast<App*>(data);
    if (rate > 0) {
        app->keyboardRepeatRate = rate;
        app->keyboardRepeatDelay = std::chrono::milliseconds{std::max(delay, 0)};
    }
}

void App::pointerEnter(void* data, wl_pointer*, uint32_t, wl_surface*, wl_fixed_t surfaceX, wl_fixed_t surfaceY)
{
    auto* app = static_cast<App*>(data);
    app->pointerX = static_cast<float>(wl_fixed_to_double(surfaceX));
    app->pointerY = static_cast<float>(wl_fixed_to_double(surfaceY));
}

void App::pointerLeave(void* data, wl_pointer*, uint32_t, wl_surface*)
{
    static_cast<App*>(data)->mouseSelectingText = false;
}

void App::pointerMotion(void* data, wl_pointer*, uint32_t, wl_fixed_t surfaceX, wl_fixed_t surfaceY)
{
    auto* app = static_cast<App*>(data);
    app->pointerX = static_cast<float>(wl_fixed_to_double(surfaceX));
    app->pointerY = static_cast<float>(wl_fixed_to_double(surfaceY));
    if (app->mouseSelectingText) {
        const size_t nextIndex = app->textIndexAtPointer(app->pointerX);
        if (nextIndex != app->textCursorIndex) {
            app->moveCursor(nextIndex, true);
        }
    }
}

void App::pointerButton(void* data, wl_pointer*, uint32_t serial, uint32_t time, uint32_t button, uint32_t state)
{
    auto* app = static_cast<App*>(data);
    if (app->closing) {
        app->mouseSelectingText = false;
        return;
    }
    if (button != BTN_LEFT) {
        return;
    }

    if (state == WL_POINTER_BUTTON_STATE_PRESSED) {
        app->lastInputSerial = serial;
        const ui::Rect field = app->textFieldRect();
        if (app->pointerX >= field.x && app->pointerX <= field.x + field.width &&
            app->pointerY >= field.y && app->pointerY <= field.y + field.height) {
            app->mouseSelectingText = true;
            app->textCursorIndex = app->textIndexAtPointer(app->pointerX);
            app->textSelectionAnchor = app->textCursorIndex;
            app->refreshUi();
        }
        if (const auto entryIndex = app->desktopEntryIndexAtPointer(); entryIndex.has_value()) {
            const bool doubleClick = app->lastClickedDesktopEntryIndex == *entryIndex &&
                time - app->lastClickTime <= 500;
            app->selectedDesktopEntryIndex = *entryIndex;
            app->clampDesktopNavigation();
            app->lastClickedDesktopEntryIndex = *entryIndex;
            app->lastClickTime = time;
            app->refreshUi();
            if (doubleClick) {
                if (app->multiLaunchMode) {
                    app->toggleSelectedDesktopEntryMultiLaunch();
                } else {
                    app->launchSelectedDesktopEntry();
                }
            }
        }
    } else {
        app->mouseSelectingText = false;
    }
}
void App::pointerAxis(void* data, wl_pointer* pointer, uint32_t, uint32_t axis, wl_fixed_t value)
{
    if (axis != WL_POINTER_AXIS_VERTICAL_SCROLL) {
        return;
    }

    auto* app = static_cast<App*>(data);
    app->pointerScroll.pendingAxis += wl_fixed_to_double(value);
    if (wl_proxy_get_version(reinterpret_cast<wl_proxy*>(pointer)) < WL_POINTER_FRAME_SINCE_VERSION) {
        app->flushPointerScroll();
    }
}
void App::pointerFrame(void* data, wl_pointer*)
{
    static_cast<App*>(data)->flushPointerScroll();
}
void App::pointerAxisSource(void*, wl_pointer*, uint32_t) {}
void App::pointerAxisStop(void*, wl_pointer*, uint32_t, uint32_t) {}
void App::pointerAxisDiscrete(void* data, wl_pointer*, uint32_t axis, int32_t discrete)
{
    if (axis != WL_POINTER_AXIS_VERTICAL_SCROLL) {
        return;
    }
    auto* app = static_cast<App*>(data);
    app->pointerScroll.pendingDiscrete += discrete;
    app->pointerScroll.hasDiscrete = true;
}
void App::pointerAxisValue120(void* data, wl_pointer*, uint32_t axis, int32_t value120)
{
    if (axis != WL_POINTER_AXIS_VERTICAL_SCROLL) {
        return;
    }
    auto* app = static_cast<App*>(data);
    app->pointerScroll.pendingValue120 += value120;
    app->pointerScroll.hasValue120 = true;
}
void App::pointerAxisRelativeDirection(void*, wl_pointer*, uint32_t, uint32_t) {}

void App::seatCapabilities(void* data, wl_seat* seat, uint32_t capabilities)
{
    auto* app = static_cast<App*>(data);

    if ((capabilities & WL_SEAT_CAPABILITY_KEYBOARD) != 0 && app->keyboard == nullptr) {
        app->keyboard = wl_seat_get_keyboard(seat);
        static constexpr wl_keyboard_listener keyboardListener = {
            keyboardKeymap,
            keyboardEnter,
            keyboardLeave,
            keyboardKey,
            keyboardModifiers,
            keyboardRepeatInfo,
        };
        wl_keyboard_add_listener(app->keyboard, &keyboardListener, app);
    } else if ((capabilities & WL_SEAT_CAPABILITY_KEYBOARD) == 0 && app->keyboard != nullptr) {
        app->stopKeyRepeat();
        wl_keyboard_release(app->keyboard);
        app->keyboard = nullptr;
    }

    if ((capabilities & WL_SEAT_CAPABILITY_POINTER) != 0 && app->pointer == nullptr) {
        app->pointer = wl_seat_get_pointer(seat);
        static constexpr wl_pointer_listener pointerListener = {
            pointerEnter,
            pointerLeave,
            pointerMotion,
            pointerButton,
            pointerAxis,
            pointerFrame,
            pointerAxisSource,
            pointerAxisStop,
            pointerAxisDiscrete,
            pointerAxisValue120,
            pointerAxisRelativeDirection,
            nullptr,
        };
        wl_pointer_add_listener(app->pointer, &pointerListener, app);
    } else if ((capabilities & WL_SEAT_CAPABILITY_POINTER) == 0 && app->pointer != nullptr) {
        wl_pointer_release(app->pointer);
        app->pointer = nullptr;
    }
}

void App::seatName(void*, wl_seat*, const char*) {}

void App::initWindow()
{
    display = wl_display_connect(nullptr);
    if (display == nullptr) {
        throw std::runtime_error("failed to connect to Wayland display");
    }

    registry = wl_display_get_registry(display);
    static constexpr wl_registry_listener registryListener = {
        registryGlobal,
        registryGlobalRemove,
    };
    wl_registry_add_listener(registry, &registryListener, this);
    wl_display_roundtrip(display);

    if (compositor == nullptr) {
        throw std::runtime_error("Wayland compositor global is unavailable");
    }
    if (layerShell == nullptr) {
        throw std::runtime_error("zwlr_layer_shell_v1 global is unavailable");
    }
    if (seat == nullptr) {
        throw std::runtime_error("Wayland seat global is unavailable");
    }

    static constexpr wl_seat_listener seatListener = {
        seatCapabilities,
        seatName,
    };
    wl_seat_add_listener(seat, &seatListener, this);
    clipboard.initialize(display, seat);
    wl_display_roundtrip(display);

    waylandSurface = wl_compositor_create_surface(compositor);
    if (waylandSurface == nullptr) {
        throw std::runtime_error("failed to create Wayland surface");
    }

    layerSurface = zwlr_layer_shell_v1_get_layer_surface(
        layerShell,
        waylandSurface,
        nullptr,
        ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY,
        "bifrost"
    );
    if (layerSurface == nullptr) {
        throw std::runtime_error("failed to create layer surface");
    }

    static zwlr_layer_surface_v1_listener layerSurfaceListener = {
        layerSurfaceConfigure,
        layerSurfaceClosed,
    };
    wl_proxy_add_listener(
        reinterpret_cast<wl_proxy*>(layerSurface),
        reinterpret_cast<void (**)(void)>(&layerSurfaceListener),
        this
    );

    zwlr_layer_surface_v1_set_anchor(
        layerSurface,
        ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
            ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
            ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
            ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT
    );
    zwlr_layer_surface_v1_set_size(layerSurface, 0, 0);
    zwlr_layer_surface_v1_set_margin(layerSurface, 0, 0, 0, 0);
    zwlr_layer_surface_v1_set_exclusive_zone(layerSurface, -1);
    zwlr_layer_surface_v1_set_keyboard_interactivity(
        layerSurface,
        ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE
    );

    wl_surface_commit(waylandSurface);

    while (!configured && running) {
        if (wl_display_dispatch(display) == -1) {
            throw std::runtime_error("failed while waiting for layer surface configure");
        }
    }
}

void App::setInputRegion()
{
    WlRegionPtr inputRegion(wl_compositor_create_region(compositor));
    if (inputRegion == nullptr) {
        throw std::runtime_error("failed to create Wayland input region");
    }

    const uint32_t width = swapchainExtent.width == 0 ? surfaceWidth : swapchainExtent.width;
    const uint32_t height = swapchainExtent.height == 0 ? surfaceHeight : swapchainExtent.height;
    if (width > 0 && height > 0) {
        wl_region_add(inputRegion.get(), 0, 0, static_cast<int32_t>(width), static_cast<int32_t>(height));
    }

    wl_surface_set_input_region(waylandSurface, inputRegion.get());
    wl_surface_commit(waylandSurface);
}

void App::requestFrameCallback()
{
    if (frameCallback != nullptr) {
        return;
    }

    frameCallback = wl_surface_frame(waylandSurface);
    if (frameCallback == nullptr) {
        throw std::runtime_error("failed to create Wayland frame callback");
    }

    static constexpr wl_callback_listener listener = {
        frameDone,
    };
    wl_callback_add_listener(frameCallback, &listener, this);
    frameReady = false;
}

void App::cancelFrameCallback()
{
    if (frameCallback != nullptr) {
        wl_callback_destroy(frameCallback);
        frameCallback = nullptr;
    }
    frameReady = true;
}

void App::mainLoop()
{
    bool hadActiveUiAnimation = false;
    bool initialFramePending = true;
    while (running) {
        const bool animationActive = uiAnimationActive();
        if (!animationActive && hadActiveUiAnimation) {
            uiDirty = true;
        }
        hadActiveUiAnimation = animationActive;

        if (frameReady && (initialFramePending || uiDirty || animationActive)) {
            if (drawFrame()) {
                initialFramePending = false;
            }
        }
        if (closing && !closeFadeOutActive()) {
            running = false;
            break;
        }
        const bool framePending = initialFramePending || uiDirty || animationActive;
        const int timeoutMilliseconds = frameReady && framePending
            ? static_cast<int>(config().animation.frame_timeout.count())
            : -1;
        dispatchWaylandEvents(timeoutMilliseconds);
    }

    vkDeviceWaitIdle(device);
}

void App::cleanup()
{
    if (device != VK_NULL_HANDLE) {
        cleanupSwapchain();
        destroyTextureAtlasResources();
        if (textureAtlasDescriptorSetLayout != VK_NULL_HANDLE) {
            vkDestroyDescriptorSetLayout(device, textureAtlasDescriptorSetLayout, nullptr);
            textureAtlasDescriptorSetLayout = VK_NULL_HANDLE;
        }

        destroyPresentReadySemaphores();

        for (VkSemaphore semaphore : imageAvailableSemaphores) {
            if (semaphore != VK_NULL_HANDLE) {
                vkDestroySemaphore(device, semaphore, nullptr);
            }
        }
        imageAvailableSemaphores.clear();

        for (VkFence fence : inFlightFences) {
            if (fence != VK_NULL_HANDLE) {
                vkDestroyFence(device, fence, nullptr);
            }
        }
        inFlightFences.clear();

        if (commandPool != VK_NULL_HANDLE) {
            vkDestroyCommandPool(device, commandPool, nullptr);
            commandPool = VK_NULL_HANDLE;
        }
        vkDestroyDevice(device, nullptr);
        device = VK_NULL_HANDLE;
    }

    if (surface != VK_NULL_HANDLE && instance != VK_NULL_HANDLE) {
        vkDestroySurfaceKHR(instance, surface, nullptr);
        surface = VK_NULL_HANDLE;
    }
    if (instance != VK_NULL_HANDLE) {
        vkDestroyInstance(instance, nullptr);
        instance = VK_NULL_HANDLE;
    }

    if (keyboardRepeatTimerFd != -1) {
        close(keyboardRepeatTimerFd);
        keyboardRepeatTimerFd = -1;
    }
    clipboard.reset();
    if (pointer != nullptr) {
        wl_pointer_release(pointer);
        pointer = nullptr;
    }
    if (keyboard != nullptr) {
        wl_keyboard_release(keyboard);
        keyboard = nullptr;
    }
    if (xkbState != nullptr) {
        xkb_state_unref(xkbState);
        xkbState = nullptr;
    }
    if (xkbKeymap != nullptr) {
        xkb_keymap_unref(xkbKeymap);
        xkbKeymap = nullptr;
    }
    if (xkbContext != nullptr) {
        xkb_context_unref(xkbContext);
        xkbContext = nullptr;
    }
    if (layerSurface != nullptr) {
        zwlr_layer_surface_v1_destroy(layerSurface);
        layerSurface = nullptr;
    }
    cancelFrameCallback();
    if (waylandSurface != nullptr) {
        wl_surface_destroy(waylandSurface);
        waylandSurface = nullptr;
    }
    if (seat != nullptr) {
        wl_seat_destroy(seat);
        seat = nullptr;
    }
    if (layerShell != nullptr) {
        zwlr_layer_shell_v1_destroy(layerShell);
        layerShell = nullptr;
    }
    if (compositor != nullptr) {
        wl_compositor_destroy(compositor);
        compositor = nullptr;
    }
    if (registry != nullptr) {
        wl_registry_destroy(registry);
        registry = nullptr;
    }
    if (display != nullptr) {
        wl_display_disconnect(display);
        display = nullptr;
    }
}

void App::dispatchWaylandEvents(int timeoutMilliseconds)
{
    handleKeyboardRepeat();

    if (wl_display_dispatch_pending(display) == -1) {
        running = false;
        return;
    }
    if (!running) {
        return;
    }

    while (wl_display_prepare_read(display) != 0) {
        if (wl_display_dispatch_pending(display) == -1) {
            running = false;
            return;
        }
    }

    wl_display_flush(display);

    std::array<pollfd, 2> polls{};
    nfds_t pollCount = 1;
    polls[0].fd = wl_display_get_fd(display);
    polls[0].events = POLLIN;
    if (keyboardRepeatTimerFd != -1) {
        polls[1].fd = keyboardRepeatTimerFd;
        polls[1].events = POLLIN;
        pollCount = 2;
    }

    const int pollResult = poll(polls.data(), pollCount, timeoutMilliseconds);
    if (pollResult <= 0) {
        wl_display_cancel_read(display);
        return;
    }

    if (pollResult > 0 && pollCount > 1 && (polls[1].revents & POLLIN) != 0) {
        handleKeyboardRepeat();
    }

    if ((polls[0].revents & POLLIN) != 0) {
        if (wl_display_read_events(display) == -1) {
            running = false;
            return;
        }
    } else {
        wl_display_cancel_read(display);
    }

    if (wl_display_dispatch_pending(display) == -1) {
        running = false;
        return;
    }

    wl_display_flush(display);
}

} // namespace bifrost
