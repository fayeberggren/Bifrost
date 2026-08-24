#pragma once

#define VK_USE_PLATFORM_WAYLAND_KHR
#include <vulkan/vulkan.h>

#include "bifrost/layer_shell.hpp"
#include "bifrost/clipboard.hpp"
#include "bifrost/desktop_entry.hpp"
#include "bifrost/texture_atlas.hpp"
#include "bifrost/ui.hpp"
#include "bifrost/config.hpp"

#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace bifrost {

struct QueueFamilyIndices {
    std::optional<uint32_t> graphicsFamily;
    std::optional<uint32_t> presentFamily;

    [[nodiscard]] bool complete() const;
};

struct SwapchainSupport {
    VkSurfaceCapabilitiesKHR capabilities{};
    std::vector<VkSurfaceFormatKHR> formats;
    std::vector<VkPresentModeKHR> presentModes;
};

class App {
public:
    void run();

private:
    struct PointerScrollState {
        double pendingAxis = 0.0;
        double axisRemainder = 0.0;
        int32_t pendingDiscrete = 0;
        int32_t pendingValue120 = 0;
        int32_t value120Remainder = 0;
        bool hasDiscrete = false;
        bool hasValue120 = false;
    };

    struct SelectionHighlightSample {
        float y = 0.0f;
        float velocity = 0.0f;
    };

    wl_display* display = nullptr;
    wl_registry* registry = nullptr;
    wl_compositor* compositor = nullptr;
    wl_seat* seat = nullptr;
    wl_keyboard* keyboard = nullptr;
    wl_pointer* pointer = nullptr;
    Clipboard clipboard;
    uint32_t lastInputSerial = 0;
    xkb_context* xkbContext = nullptr;
    xkb_keymap* xkbKeymap = nullptr;
    xkb_state* xkbState = nullptr;
    wl_surface* waylandSurface = nullptr;
    wl_callback* frameCallback = nullptr;
    zwlr_layer_shell_v1* layerShell = nullptr;
    zwlr_layer_surface_v1* layerSurface = nullptr;

    bool running = true;
    bool closing = false;
    bool configured = false;
    bool framebufferResized = false;
    bool frameReady = true;
    uint32_t surfaceWidth = 0;
    uint32_t surfaceHeight = 0;
    std::string textFieldValue;
    size_t textCursorIndex = 0;
    size_t textSelectionAnchor = 0;
    std::vector<DesktopEntry> desktopEntries;
    mutable std::vector<const DesktopEntry*> orderedDesktopEntryCache;
    mutable std::vector<const DesktopEntry*> filteredDesktopEntryCache;
    mutable std::string filteredDesktopEntryQuery;
    mutable bool desktopEntryOrderDirty = true;
    size_t selectedDesktopEntryIndex = 0;
    size_t firstVisibleDesktopEntryIndex = 0;
    bool multiLaunchMode = false;
    std::vector<DesktopEntry*> multiLaunchEntries;
    size_t lastClickedDesktopEntryIndex = std::numeric_limits<size_t>::max();
    uint32_t lastClickTime = 0;
    float pointerX = 0.0f;
    float pointerY = 0.0f;
    PointerScrollState pointerScroll;
    bool mouseSelectingText = false;
    int32_t keyboardRepeatRate = 25;
    std::chrono::milliseconds keyboardRepeatDelay{600};
    int keyboardRepeatTimerFd = -1;
    std::optional<uint32_t> repeatingKey;
    std::chrono::steady_clock::time_point backgroundTintFadeStart;
    std::chrono::steady_clock::time_point closeFadeOutStart;
    std::chrono::steady_clock::time_point mainMenuAnimationStart;
    std::chrono::steady_clock::time_point listAnimationStart;
    std::chrono::steady_clock::time_point listScrollAnimationStart;
    std::chrono::steady_clock::time_point selectionHighlightAnimationStart;
    std::chrono::milliseconds selectionHighlightAnimationDuration{0};
    std::chrono::steady_clock::time_point multiLaunchModeAnimationStart;
    float listAnimationStartVisibleCount = 0.0f;
    size_t listAnimationTargetVisibleCount = 0;
    float listAnimationStartPanelY = 0.0f;
    float listAnimationTargetPanelY = 0.0f;
    float listAnimationStartPanelHeight = 0.0f;
    float listAnimationTargetPanelHeight = 0.0f;
    std::vector<const DesktopEntry*> listAnimationPreviousVisibleEntries;
    std::vector<const DesktopEntry*> lastAnimatedVisibleEntries;
    size_t lastAnimatedFirstVisibleDesktopEntryIndex = 0;
    size_t lastAnimatedSelectedDesktopEntryIndex = 0;
    float listScrollAnimationStartOffset = 0.0f;
    float selectionHighlightAnimationStartY = 0.0f;
    float selectionHighlightAnimationStartVelocity = 0.0f;
    float selectionHighlightAnimationTargetY = 0.0f;
    float closeFadeOutStartBackgroundOpacity = 1.0f;
    float multiLaunchModeAnimationStartProgress = 0.0f;

    VkInstance instance = VK_NULL_HANDLE;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue graphicsQueue = VK_NULL_HANDLE;
    VkQueue presentQueue = VK_NULL_HANDLE;

    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    std::vector<VkImage> swapchainImages;
    VkFormat swapchainImageFormat = VK_FORMAT_UNDEFINED;
    VkCompositeAlphaFlagBitsKHR swapchainCompositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    VkExtent2D swapchainExtent{};
    std::vector<VkImageView> swapchainImageViews;
    std::vector<VkFramebuffer> swapchainFramebuffers;

    VkRenderPass renderPass = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
    VkPipeline graphicsPipeline = VK_NULL_HANDLE;
    VkCommandPool commandPool = VK_NULL_HANDLE;
    std::vector<VkCommandBuffer> commandBuffers;

    std::array<VkBuffer, maxFramesInFlight> vertexBuffers{};
    std::array<VkDeviceMemory, maxFramesInFlight> vertexBufferMemories{};
    std::array<VkDeviceSize, maxFramesInFlight> vertexBufferCapacities{};
    std::array<void*, maxFramesInFlight> vertexBufferMappings{};
    ui::TextureAtlas textureAtlas;
    VkDescriptorSetLayout textureAtlasDescriptorSetLayout = VK_NULL_HANDLE;
    VkDescriptorPool textureAtlasDescriptorPool = VK_NULL_HANDLE;
    VkSampler textureAtlasSampler = VK_NULL_HANDLE;
    std::array<VkImage, maxFramesInFlight> textureAtlasImages{};
    std::array<VkDeviceMemory, maxFramesInFlight> textureAtlasImageMemories{};
    std::array<VkImageView, maxFramesInFlight> textureAtlasImageViews{};
    std::array<VkDescriptorSet, maxFramesInFlight> textureAtlasDescriptorSets{};
    std::array<VkBuffer, maxFramesInFlight> textureAtlasStagingBuffers{};
    std::array<VkDeviceMemory, maxFramesInFlight> textureAtlasStagingMemories{};
    std::array<VkDeviceSize, maxFramesInFlight> textureAtlasStagingCapacities{};
    std::array<uint64_t, maxFramesInFlight> textureAtlasImageGenerations{};
    std::array<uint64_t, maxFramesInFlight> pendingTextureAtlasGenerations{};
    std::array<bool, maxFramesInFlight> textureAtlasImagesInitialized{};
    std::vector<ui::Vertex> uiVertices;
    bool uiDirty = true;

    std::vector<VkSemaphore> imageAvailableSemaphores;
    std::vector<VkSemaphore> presentReadySemaphores;
    std::vector<VkFence> inFlightFences;
    std::vector<VkFence> imagesInFlight;
    uint32_t currentFrame = 0;

    static void registryGlobal(void* data, wl_registry* registry, uint32_t name, const char* interface, uint32_t version);
    static void registryGlobalRemove(void* data, wl_registry* registry, uint32_t name);
    static void layerSurfaceConfigure(
        void* data,
        zwlr_layer_surface_v1* surface,
        uint32_t serial,
        uint32_t width,
        uint32_t height
    );
    static void layerSurfaceClosed(void* data, zwlr_layer_surface_v1* surface);
    static void frameDone(void* data, wl_callback* callback, uint32_t time);
    static void keyboardKeymap(void* data, wl_keyboard* keyboard, uint32_t format, int32_t fd, uint32_t size);
    static void keyboardEnter(void* data, wl_keyboard* keyboard, uint32_t serial, wl_surface* surface, wl_array* keys);
    static void keyboardLeave(void* data, wl_keyboard* keyboard, uint32_t serial, wl_surface* surface);
    static void keyboardKey(void* data, wl_keyboard* keyboard, uint32_t serial, uint32_t time, uint32_t key, uint32_t state);
    static void keyboardModifiers(
        void* data,
        wl_keyboard* keyboard,
        uint32_t serial,
        uint32_t modsDepressed,
        uint32_t modsLatched,
        uint32_t modsLocked,
        uint32_t group
    );
    static void keyboardRepeatInfo(void* data, wl_keyboard* keyboard, int32_t rate, int32_t delay);
    static void pointerEnter(
        void* data,
        wl_pointer* pointer,
        uint32_t serial,
        wl_surface* surface,
        wl_fixed_t surfaceX,
        wl_fixed_t surfaceY
    );
    static void pointerLeave(void* data, wl_pointer* pointer, uint32_t serial, wl_surface* surface);
    static void pointerMotion(void* data, wl_pointer* pointer, uint32_t time, wl_fixed_t surfaceX, wl_fixed_t surfaceY);
    static void pointerButton(
        void* data,
        wl_pointer* pointer,
        uint32_t serial,
        uint32_t time,
        uint32_t button,
        uint32_t state
    );
    static void pointerAxis(void* data, wl_pointer* pointer, uint32_t time, uint32_t axis, wl_fixed_t value);
    static void pointerFrame(void* data, wl_pointer* pointer);
    static void pointerAxisSource(void* data, wl_pointer* pointer, uint32_t axisSource);
    static void pointerAxisStop(void* data, wl_pointer* pointer, uint32_t time, uint32_t axis);
    static void pointerAxisDiscrete(void* data, wl_pointer* pointer, uint32_t axis, int32_t discrete);
    static void pointerAxisValue120(void* data, wl_pointer* pointer, uint32_t axis, int32_t value120);
    static void pointerAxisRelativeDirection(void* data, wl_pointer* pointer, uint32_t axis, uint32_t direction);
    static void seatCapabilities(void* data, wl_seat* seat, uint32_t capabilities);
    static void seatName(void* data, wl_seat* seat, const char* name);

    void initWindow();
    void loadDesktopEntries();
    void preloadInitialVisibleAssets();
    void loadPinnedDesktopEntries();
    void savePinnedDesktopEntries() const;
    void loadDesktopEntryRankings();
    void ensureDesktopEntryCaches() const;
    void invalidateDesktopEntryOrder();
    void saveDesktopEntryRankings() const;
    void recordDesktopEntryLaunch(DesktopEntry& entry);
    void setInputRegion();
    void requestFrameCallback();
    void cancelFrameCallback();
    void initVulkan();
    void mainLoop();
    void cleanup();
    void createInstance();
    void createSurface();
    void pickPhysicalDevice();
    void createLogicalDevice();
    void createSwapchain();
    void createImageViews();
    void createRenderPass();
    void createTextureAtlasDescriptorSetLayout();
    void createGraphicsPipeline();
    void createFramebuffers();
    void createCommandPool();
    void createUiVertexBuffer();
    void createCommandBuffers();
    void createSyncObjects();
    void createPresentReadySemaphores();
    void destroyPresentReadySemaphores();
    void recordCommandBuffer(VkCommandBuffer commandBuffer, uint32_t imageIndex, size_t frameIndex);
    bool drawFrame();
    void recreateSwapchain();
    void cleanupSwapchain();
    void destroyUiVertexBuffer();
    void destroyUiVertexBuffer(size_t frameIndex);
    void uploadUiVertexBuffer(size_t frameIndex);
    void createTextureAtlasResources();
    void destroyTextureAtlasResources();
    void prepareTextureAtlasUpload(size_t frameIndex);
    void recordTextureAtlasUpload(VkCommandBuffer commandBuffer, size_t frameIndex);
    void rebuildUi();
    void refreshUi();
    void flushPointerScroll();
    void insertText(std::string_view value);
    void deleteBackward();
    void deleteForward();
    void deleteSelection();
    bool handleKey(uint32_t key, bool allowSingleShotShortcuts);
    void beginKeyRepeat(uint32_t key);
    void stopKeyRepeat(uint32_t key);
    void stopKeyRepeat();
    void handleKeyboardRepeat();
    void moveCursor(size_t nextIndex, bool extendSelection);
    void moveCursorByWord(bool forward, bool extendSelection);
    void selectAllText();
    void copySelectionToClipboard();
    void cutSelectionToClipboard();
    void pasteFromClipboard();
    void resetDesktopNavigation();
    void clampDesktopNavigation();
    void moveDesktopSelection(int delta);
    void toggleSelectedDesktopEntryPin();
    void moveSelectedDesktopEntryPin(int delta);
    void toggleMultiLaunchMode();
    void toggleSelectedDesktopEntryMultiLaunch();
    void launchMultiSelectedDesktopEntries();
    void launchSelectedDesktopEntry();
    void launchDesktopEntry(DesktopEntry& entry, bool closeAfterLaunch = true);
    void requestClose();
    void selectDesktopEntry(const DesktopEntry* entry);
    [[nodiscard]] bool isMultiLaunchEntrySelected(const DesktopEntry* entry) const;

    [[nodiscard]] ui::Rect textFieldRect() const;
    [[nodiscard]] ui::Rect desktopListRect() const;
    [[nodiscard]] std::optional<size_t> desktopEntryIndexAtPointer() const;
    [[nodiscard]] ui::Rect panelRect(size_t visibleResultCount) const;
    [[nodiscard]] size_t visibleDesktopEntryCount() const;
    [[nodiscard]] const std::vector<const DesktopEntry*>& filteredDesktopEntries() const;
    [[nodiscard]] std::vector<DesktopEntry*> visibleDesktopEntries();
    [[nodiscard]] const std::vector<const DesktopEntry*>& orderedDesktopEntries() const;
    [[nodiscard]] DesktopEntry* selectedDesktopEntry();
    [[nodiscard]] bool hasTextSelection() const;
    [[nodiscard]] size_t textSelectionStart() const;
    [[nodiscard]] size_t textSelectionEnd() const;
    [[nodiscard]] size_t textIndexAtPointer(float x) const;
    [[nodiscard]] float backgroundTintFadeProgress() const;
    [[nodiscard]] bool backgroundTintFadeActive() const;
    [[nodiscard]] float closeFadeOutProgress() const;
    [[nodiscard]] float closeFadeOutOpacity() const;
    [[nodiscard]] bool closeFadeOutActive() const;
    [[nodiscard]] float mainMenuFadeProgress() const;
    [[nodiscard]] float mainMenuSlideProgress() const;
    [[nodiscard]] float listPopulationProgress() const;
    [[nodiscard]] bool listPopulationAnimationActive() const;
    [[nodiscard]] float animatedVisibleListCount() const;
    [[nodiscard]] float animatedPanelY() const;
    [[nodiscard]] float animatedPanelHeight() const;
    [[nodiscard]] float listScrollProgress() const;
    [[nodiscard]] bool listScrollAnimationActive() const;
    [[nodiscard]] float animatedListScrollOffset() const;
    [[nodiscard]] SelectionHighlightSample selectionHighlightSample() const;
    [[nodiscard]] bool selectionHighlightAnimationActive() const;
    [[nodiscard]] float animatedSelectionHighlightY() const;
    [[nodiscard]] float multiLaunchModeProgress() const;
    [[nodiscard]] bool multiLaunchModeAnimationActive() const;
    [[nodiscard]] bool mainMenuAnimationActive() const;
    [[nodiscard]] bool uiAnimationActive() const;

    [[nodiscard]] VkShaderModule createShaderModule(std::span<const uint32_t> code);
    [[nodiscard]] bool isDeviceSuitable(VkPhysicalDevice candidate);
    [[nodiscard]] QueueFamilyIndices findQueueFamilies(VkPhysicalDevice candidate);
    [[nodiscard]] bool checkDeviceExtensionSupport(VkPhysicalDevice candidate);
    [[nodiscard]] SwapchainSupport querySwapchainSupport(VkPhysicalDevice candidate);
    [[nodiscard]] VkSurfaceFormatKHR chooseSwapSurfaceFormat(const std::vector<VkSurfaceFormatKHR>& formats);
    [[nodiscard]] VkPresentModeKHR chooseSwapPresentMode(const std::vector<VkPresentModeKHR>& presentModes);
    [[nodiscard]] VkCompositeAlphaFlagBitsKHR chooseCompositeAlpha(VkCompositeAlphaFlagsKHR supportedCompositeAlpha);
    [[nodiscard]] VkExtent2D chooseSwapExtent(const VkSurfaceCapabilitiesKHR& capabilities);
    [[nodiscard]] uint32_t findMemoryType(uint32_t typeFilter, VkMemoryPropertyFlags properties);
    void createBuffer(
        VkDeviceSize size,
        VkBufferUsageFlags usage,
        VkMemoryPropertyFlags properties,
        VkBuffer& buffer,
        VkDeviceMemory& bufferMemory
    );
    void dispatchWaylandEvents(int timeoutMilliseconds);
};

} // namespace bifrost
