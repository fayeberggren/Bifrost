#pragma once

#include <wayland-client.h>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace bifrost {

class Clipboard {
public:
    Clipboard() = default;
    Clipboard(const Clipboard&) = delete;
    Clipboard& operator=(const Clipboard&) = delete;
    ~Clipboard();

    void bindManager(wl_registry* registry, uint32_t name, uint32_t version);
    void initialize(wl_display* display, wl_seat* seat);
    void reset();

    [[nodiscard]] bool setText(std::string_view text, uint32_t serial);
    [[nodiscard]] std::optional<std::string> text();

private:
    wl_display* display_ = nullptr;
    wl_data_device_manager* manager_ = nullptr;
    wl_data_device* device_ = nullptr;
    wl_data_offer* selectionOffer_ = nullptr;
    wl_data_offer* dragOffer_ = nullptr;
    wl_data_source* activeSource_ = nullptr;
    std::unordered_map<wl_data_offer*, std::vector<std::string>> offerMimeTypes_;
    std::unordered_map<wl_data_source*, std::string> sourceText_;

    static void offerMimeType(void* data, wl_data_offer* offer, const char* mimeType);
    static void offerSourceActions(void* data, wl_data_offer* offer, uint32_t sourceActions);
    static void offerAction(void* data, wl_data_offer* offer, uint32_t action);
    static void deviceDataOffer(void* data, wl_data_device* device, wl_data_offer* offer);
    static void deviceEnter(
        void* data,
        wl_data_device* device,
        uint32_t serial,
        wl_surface* surface,
        wl_fixed_t x,
        wl_fixed_t y,
        wl_data_offer* offer
    );
    static void deviceLeave(void* data, wl_data_device* device);
    static void deviceMotion(void* data, wl_data_device* device, uint32_t time, wl_fixed_t x, wl_fixed_t y);
    static void deviceDrop(void* data, wl_data_device* device);
    static void deviceSelection(void* data, wl_data_device* device, wl_data_offer* offer);
    static void sourceTarget(void* data, wl_data_source* source, const char* mimeType);
    static void sourceSend(void* data, wl_data_source* source, const char* mimeType, int32_t fd);
    static void sourceCancelled(void* data, wl_data_source* source);
    static void sourceDropPerformed(void* data, wl_data_source* source);
    static void sourceFinished(void* data, wl_data_source* source);
    static void sourceAction(void* data, wl_data_source* source, uint32_t action);

    void destroyOffer(wl_data_offer* offer);
    void destroySource(wl_data_source* source);
    [[nodiscard]] std::optional<std::string_view> selectionMimeType() const;
};

} // namespace bifrost
