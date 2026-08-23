#include "bifrost/app.hpp"

#include "bifrost/config.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>

#include <sys/timerfd.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon-keysyms.h>

namespace bifrost {
namespace {

const size_t maxVisibleDesktopEntries = config().layout.max_visible_entries;

bool isUtf8ContinuationByte(unsigned char value)
{
    return (value & 0xc0u) == 0x80u;
}

std::optional<size_t> utf8SequenceEnd(std::string_view value, size_t index)
{
    const unsigned char first = static_cast<unsigned char>(value[index]);
    if (first < 0x80u) {
        return index + 1;
    }

    uint32_t codepoint = 0;
    size_t length = 0;
    if ((first & 0xe0u) == 0xc0u) {
        codepoint = first & 0x1fu;
        length = 2;
    } else if ((first & 0xf0u) == 0xe0u) {
        codepoint = first & 0x0fu;
        length = 3;
    } else if ((first & 0xf8u) == 0xf0u) {
        codepoint = first & 0x07u;
        length = 4;
    } else {
        return std::nullopt;
    }

    if (index + length > value.size()) {
        return std::nullopt;
    }

    for (size_t i = 1; i < length; ++i) {
        const unsigned char next = static_cast<unsigned char>(value[index + i]);
        if (!isUtf8ContinuationByte(next)) {
            return std::nullopt;
        }
        codepoint = (codepoint << 6u) | (next & 0x3fu);
    }

    const bool overlong = (length == 2 && codepoint < 0x80u) || (length == 3 && codepoint < 0x800u) ||
                          (length == 4 && codepoint < 0x10000u);
    const bool surrogate = codepoint >= 0xd800u && codepoint <= 0xdfffu;
    if (overlong || surrogate || codepoint > 0x10ffffu || codepoint < 0x20u || codepoint == 0x7fu) {
        return std::nullopt;
    }

    return index + length;
}

std::string sanitizedUtf8Text(std::string_view value)
{
    std::string sanitized;
    sanitized.reserve(value.size());
    for (size_t i = 0; i < value.size();) {
        const std::optional<size_t> end = utf8SequenceEnd(value, i);
        if (!end.has_value()) {
            ++i;
            continue;
        }

        sanitized.append(value.substr(i, *end - i));
        i = *end;
    }
    return sanitized;
}

size_t previousUtf8Index(std::string_view value, size_t index)
{
    index = std::min(index, value.size());
    if (index == 0) {
        return 0;
    }

    --index;
    while (index > 0 && isUtf8ContinuationByte(static_cast<unsigned char>(value[index]))) {
        --index;
    }
    return index;
}

size_t nextUtf8Index(std::string_view value, size_t index)
{
    index = std::min(index, value.size());
    if (index >= value.size()) {
        return value.size();
    }

    if (const std::optional<size_t> end = utf8SequenceEnd(value, index); end.has_value()) {
        return *end;
    }
    return index + 1;
}

size_t clampUtf8Index(std::string_view value, size_t index)
{
    index = std::min(index, value.size());
    while (index > 0 && index < value.size() && isUtf8ContinuationByte(static_cast<unsigned char>(value[index]))) {
        --index;
    }
    return index;
}

timespec toTimespec(std::chrono::nanoseconds duration)
{
    duration = std::max(duration, std::chrono::nanoseconds{1});
    const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(duration);
    const auto nanoseconds = duration - seconds;
    return {
        static_cast<time_t>(seconds.count()),
        static_cast<long>(nanoseconds.count()),
    };
}

} // namespace

void App::flushPointerScroll()
{
    constexpr double continuousAxisStep = 15.0;
    int steps = 0;
    if (pointerScroll.hasValue120) {
        pointerScroll.value120Remainder += pointerScroll.pendingValue120;
        steps = pointerScroll.value120Remainder / 120;
        pointerScroll.value120Remainder -= steps * 120;
    } else if (pointerScroll.hasDiscrete) {
        steps = pointerScroll.pendingDiscrete;
    } else {
        pointerScroll.axisRemainder += pointerScroll.pendingAxis;
        steps = static_cast<int>(pointerScroll.axisRemainder / continuousAxisStep);
        pointerScroll.axisRemainder -= static_cast<double>(steps) * continuousAxisStep;
    }

    pointerScroll.pendingAxis = 0.0;
    pointerScroll.pendingDiscrete = 0;
    pointerScroll.pendingValue120 = 0;
    pointerScroll.hasDiscrete = false;
    pointerScroll.hasValue120 = false;

    if (steps != 0) {
        moveDesktopSelection(steps);
    }
}

bool App::hasTextSelection() const
{
    return textCursorIndex != textSelectionAnchor;
}

size_t App::textSelectionStart() const
{
    return std::min(textCursorIndex, textSelectionAnchor);
}

size_t App::textSelectionEnd() const
{
    return std::max(textCursorIndex, textSelectionAnchor);
}

void App::deleteSelection()
{
    if (!hasTextSelection()) {
        return;
    }

    const size_t start = textSelectionStart();
    textFieldValue.erase(start, textSelectionEnd() - start);
    textCursorIndex = start;
    textSelectionAnchor = start;
    resetDesktopNavigation();
}

void App::insertText(std::string_view value)
{
    deleteSelection();

    std::string sanitized = sanitizedUtf8Text(value);
    if (sanitized.empty()) {
        refreshUi();
        return;
    }

    textFieldValue.insert(textCursorIndex, sanitized);
    textCursorIndex += sanitized.size();
    textSelectionAnchor = textCursorIndex;
    resetDesktopNavigation();
    refreshUi();
}

void App::deleteBackward()
{
    if (hasTextSelection()) {
        deleteSelection();
    } else if (textCursorIndex > 0) {
        const size_t previousIndex = previousUtf8Index(textFieldValue, textCursorIndex);
        textFieldValue.erase(previousIndex, textCursorIndex - previousIndex);
        textCursorIndex = previousIndex;
        textSelectionAnchor = textCursorIndex;
        resetDesktopNavigation();
    }
    refreshUi();
}

void App::deleteForward()
{
    if (hasTextSelection()) {
        deleteSelection();
    } else if (textCursorIndex < textFieldValue.size()) {
        const size_t nextIndex = nextUtf8Index(textFieldValue, textCursorIndex);
        textFieldValue.erase(textCursorIndex, nextIndex - textCursorIndex);
        textSelectionAnchor = textCursorIndex;
        resetDesktopNavigation();
    }
    refreshUi();
}

bool App::handleKey(uint32_t key, bool allowSingleShotShortcuts)
{
    if (xkbState == nullptr) {
        return false;
    }

    const xkb_keycode_t keycode = key + 8;
    const xkb_keysym_t keysym = xkb_state_key_get_one_sym(xkbState, keycode);
    const bool ctrl = xkb_state_mod_name_is_active(xkbState, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) != 0;
    const bool shift = xkb_state_mod_name_is_active(xkbState, XKB_MOD_NAME_SHIFT, XKB_STATE_MODS_EFFECTIVE) != 0;

    if (allowSingleShotShortcuts && keysym == XKB_KEY_Escape) {
        requestClose();
        return false;
    }

    if (ctrl) {
        switch (keysym) {
        case XKB_KEY_a:
        case XKB_KEY_A:
            if (allowSingleShotShortcuts) {
                selectAllText();
            }
            return false;
        case XKB_KEY_c:
        case XKB_KEY_C:
            if (allowSingleShotShortcuts) {
                copySelectionToClipboard();
            }
            return false;
        case XKB_KEY_x:
        case XKB_KEY_X:
            if (allowSingleShotShortcuts) {
                cutSelectionToClipboard();
            }
            return false;
        case XKB_KEY_v:
        case XKB_KEY_V:
            if (allowSingleShotShortcuts) {
                pasteFromClipboard();
            }
            return false;
        case XKB_KEY_p:
        case XKB_KEY_P:
            if (allowSingleShotShortcuts) {
                toggleSelectedDesktopEntryPin();
            }
            return false;
        case XKB_KEY_o:
        case XKB_KEY_O:
            if (allowSingleShotShortcuts) {
                toggleMultiLaunchMode();
            }
            return false;
        case XKB_KEY_Return:
        case XKB_KEY_KP_Enter:
            if (allowSingleShotShortcuts) {
                launchMultiSelectedDesktopEntries();
            }
            return false;
        case XKB_KEY_Left:
            moveCursorByWord(false, shift);
            return true;
        case XKB_KEY_Right:
            moveCursorByWord(true, shift);
            return true;
        case XKB_KEY_BackSpace:
            if (hasTextSelection()) {
                deleteSelection();
            } else {
                moveCursorByWord(false, true);
                deleteSelection();
            }
            refreshUi();
            return true;
        case XKB_KEY_Delete:
            if (hasTextSelection()) {
                deleteSelection();
            } else {
                moveCursorByWord(true, true);
                deleteSelection();
            }
            refreshUi();
            return true;
        default:
            return false;
        }
    }

    switch (keysym) {
    case XKB_KEY_Up:
        if (shift) {
            moveSelectedDesktopEntryPin(-1);
        } else {
            moveDesktopSelection(-1);
        }
        return true;
    case XKB_KEY_Down:
        if (shift) {
            moveSelectedDesktopEntryPin(1);
        } else {
            moveDesktopSelection(1);
        }
        return true;
    case XKB_KEY_Page_Up:
        moveDesktopSelection(-static_cast<int>(maxVisibleDesktopEntries));
        return true;
    case XKB_KEY_Page_Down:
        moveDesktopSelection(static_cast<int>(maxVisibleDesktopEntries));
        return true;
    case XKB_KEY_Return:
    case XKB_KEY_KP_Enter:
        if (allowSingleShotShortcuts) {
            if (multiLaunchMode) {
                toggleSelectedDesktopEntryMultiLaunch();
            } else {
                launchSelectedDesktopEntry();
            }
        }
        return false;
    case XKB_KEY_Left:
        moveCursor(previousUtf8Index(textFieldValue, textCursorIndex), shift);
        return true;
    case XKB_KEY_Right:
        moveCursor(nextUtf8Index(textFieldValue, textCursorIndex), shift);
        return true;
    case XKB_KEY_Home:
        moveCursor(0, shift);
        return true;
    case XKB_KEY_End:
        moveCursor(textFieldValue.size(), shift);
        return true;
    case XKB_KEY_BackSpace:
        deleteBackward();
        return true;
    case XKB_KEY_Delete:
        deleteForward();
        return true;
    default:
        break;
    }

    if (shift && keysym != XKB_KEY_space && keysym < 0x20) {
        return false;
    }

    std::array<char, 32> text{};
    const int length = xkb_state_key_get_utf8(xkbState, keycode, text.data(), text.size());
    if (length > 0 && static_cast<size_t>(length) < text.size()) {
        insertText(std::string_view{text.data(), static_cast<size_t>(length)});
        return true;
    }

    return false;
}

void App::beginKeyRepeat(uint32_t key)
{
    if (keyboardRepeatRate <= 0) {
        stopKeyRepeat();
        return;
    }

    if (keyboardRepeatTimerFd == -1) {
        keyboardRepeatTimerFd = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC | TFD_NONBLOCK);
        if (keyboardRepeatTimerFd == -1) {
            stopKeyRepeat();
            return;
        }
    }

    const auto interval = std::chrono::nanoseconds{std::max<int64_t>(
        1,
        1'000'000'000LL / static_cast<int64_t>(keyboardRepeatRate)
    )};

    itimerspec timer{};
    timer.it_value = toTimespec(std::chrono::duration_cast<std::chrono::nanoseconds>(keyboardRepeatDelay));
    timer.it_interval = toTimespec(interval);
    if (timerfd_settime(keyboardRepeatTimerFd, 0, &timer, nullptr) == -1) {
        stopKeyRepeat();
        return;
    }

    repeatingKey = key;
}

void App::stopKeyRepeat(uint32_t key)
{
    if (repeatingKey == key) {
        stopKeyRepeat();
    }
}

void App::stopKeyRepeat()
{
    repeatingKey.reset();
    if (keyboardRepeatTimerFd != -1) {
        itimerspec timer{};
        timerfd_settime(keyboardRepeatTimerFd, 0, &timer, nullptr);
    }
}

void App::handleKeyboardRepeat()
{
    if (!repeatingKey.has_value() || keyboardRepeatTimerFd == -1) {
        return;
    }

    uint64_t repeatCount = 0;
    if (read(keyboardRepeatTimerFd, &repeatCount, sizeof(repeatCount)) != sizeof(repeatCount)) {
        return;
    }

    repeatCount = std::min<uint64_t>(repeatCount, 32);
    for (uint64_t i = 0; running && repeatingKey.has_value() && i < repeatCount; ++i) {
        handleKey(*repeatingKey, false);
    }
}

void App::moveCursor(size_t nextIndex, bool extendSelection)
{
    const size_t previousCursor = textCursorIndex;
    const size_t previousAnchor = textSelectionAnchor;

    textCursorIndex = clampUtf8Index(textFieldValue, nextIndex);
    if (!extendSelection) {
        textSelectionAnchor = textCursorIndex;
    }
    if (textCursorIndex != previousCursor || textSelectionAnchor != previousAnchor) {
        refreshUi();
    }
}

void App::moveCursorByWord(bool forward, bool extendSelection)
{
    size_t index = textCursorIndex;
    if (forward) {
        while (index < textFieldValue.size() && std::isalnum(static_cast<unsigned char>(textFieldValue[index])) == 0) {
            index = nextUtf8Index(textFieldValue, index);
        }
        while (index < textFieldValue.size() && std::isalnum(static_cast<unsigned char>(textFieldValue[index])) != 0) {
            index = nextUtf8Index(textFieldValue, index);
        }
    } else {
        while (index > 0) {
            const size_t previousIndex = previousUtf8Index(textFieldValue, index);
            if (std::isalnum(static_cast<unsigned char>(textFieldValue[previousIndex])) != 0) {
                break;
            }
            index = previousIndex;
        }
        while (index > 0) {
            const size_t previousIndex = previousUtf8Index(textFieldValue, index);
            if (std::isalnum(static_cast<unsigned char>(textFieldValue[previousIndex])) == 0) {
                break;
            }
            index = previousIndex;
        }
    }
    moveCursor(index, extendSelection);
}

void App::selectAllText()
{
    textSelectionAnchor = 0;
    textCursorIndex = textFieldValue.size();
    refreshUi();
}

void App::copySelectionToClipboard() const
{
    if (!hasTextSelection()) {
        return;
    }

    FILE* pipe = popen("wl-copy", "w");
    if (pipe == nullptr) {
        return;
    }
    const std::string_view selection{
        textFieldValue.data() + textSelectionStart(),
        textSelectionEnd() - textSelectionStart(),
    };
    fwrite(selection.data(), 1, selection.size(), pipe);
    pclose(pipe);
}

void App::cutSelectionToClipboard()
{
    if (!hasTextSelection()) {
        return;
    }

    copySelectionToClipboard();
    deleteSelection();
    refreshUi();
}

void App::pasteFromClipboard()
{
    FILE* pipe = popen("wl-paste -n -t text", "r");
    if (pipe == nullptr) {
        return;
    }

    std::string pasted;
    std::array<char, 256> buffer{};
    while (const size_t count = fread(buffer.data(), 1, buffer.size(), pipe)) {
        pasted.append(buffer.data(), count);
    }
    if (pclose(pipe) != 0) {
        return;
    }
    insertText(pasted);
}

} // namespace bifrost
