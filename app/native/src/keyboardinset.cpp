#include "keyboardinset.h"

#include <bb/device/DisplayInfo>
#include <bps/navigator.h>
#include <bps/virtualkeyboard.h>

namespace {
const int kPassportMinPixels = 1080;
// 10.3 design-unit table: Passport is 12 px per du. One symbol row is about
// 15 du. Used only when neither keyboard service reports a top edge.
const int kPassportPxPerDu = 12;
const int kPassportSoftRowDu = 15;
const int kMinCoveredPixels = 48;
}

KeyboardInset::KeyboardInset(QObject *parent)
    : QObject(parent),
      m_height(0),
      m_softRow(0),
      m_limit(0),
      m_screenHeight(0),
      m_vkHeight(0),
      m_navCovered(0),
      m_vkDomain(0),
      m_navDomain(0),
      m_passport(false) {
    const QSize pixels = bb::device::DisplayInfo().pixelSize();
    m_screenHeight = pixels.height();
    m_passport = pixels.width() >= kPassportMinPixels
            && pixels.height() >= kPassportMinPixels;
    if (!m_passport)
        return;

    m_softRow = kPassportSoftRowDu * kPassportPxPerDu;
    m_limit = pixels.height() - 160;
    if (m_limit < m_softRow)
        m_limit = m_softRow;

    // Physical-keyboard devices often leave virtualkeyboard height at 0.
    // Navigator position is the top of whatever is actually covering the glass.
    m_vkDomain = virtualkeyboard_get_domain();
    m_navDomain = navigator_get_domain();
    subscribe(m_vkDomain);
    subscribe(m_navDomain);
    virtualkeyboard_request_events(0);
    navigator_set_keyboard_tracking(true);
}

int KeyboardInset::coveredFromTop(int top) const {
    if (top <= 0 || m_screenHeight <= 0 || top >= m_screenHeight)
        return 0;
    int covered = m_screenHeight - top;
    if (covered < kMinCoveredPixels)
        return 0;
    if (covered > m_limit)
        covered = m_limit;
    return covered;
}

void KeyboardInset::setHeight(int height) {
    if (height < 0)
        height = 0;
    if (height > m_limit)
        height = m_limit;
    if (m_height == height)
        return;
    m_height = height;
    emit heightChanged();
}

void KeyboardInset::publish() {
    int covered = m_vkHeight;
    if (m_navCovered > covered)
        covered = m_navCovered;
    setHeight(covered);
}

void KeyboardInset::event(bps_event_t *event) {
    if (!event || !m_passport)
        return;
    const int domain = bps_event_get_domain(event);
    const int code = bps_event_get_code(event);
    if (domain == m_vkDomain) {
        if (code == VIRTUALKEYBOARD_EVENT_HIDDEN) {
            m_vkHeight = 0;
        } else if (code == VIRTUALKEYBOARD_EVENT_INFO) {
            const int height = virtualkeyboard_event_get_height(event);
            m_vkHeight = height > 0 ? height : 0;
        } else if (code == VIRTUALKEYBOARD_EVENT_VISIBLE) {
            int height = 0;
            if (virtualkeyboard_get_height(&height) == BPS_SUCCESS && height > 0)
                m_vkHeight = height;
            else
                return;
        } else {
            return;
        }
        publish();
        return;
    }
    if (domain != m_navDomain)
        return;
    if (code == NAVIGATOR_KEYBOARD_STATE) {
        const int state = navigator_event_get_keyboard_state(event);
        if (state != NAVIGATOR_KEYBOARD_CLOSED)
            return;
        m_navCovered = 0;
        m_vkHeight = 0;
    } else if (code == NAVIGATOR_KEYBOARD_POSITION) {
        m_navCovered = coveredFromTop(navigator_event_get_keyboard_position(event));
    } else {
        return;
    }
    publish();
}
