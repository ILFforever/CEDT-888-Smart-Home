#ifndef CALL_PAGE_H
#define CALL_PAGE_H

// ============================================================================
// Incoming doorbell call (SCREEN_INCOMING_CALL).
//
// When the doorbell rings, the Hub no longer opens the camera by itself: it shows this page with
// Answer / Decline. Answer opens the live view (the doorbell's call); Decline, or no answer within
// CALL_RING_TIMEOUT_MS, goes back to the page that was on screen. So when nobody is home the
// doorbell camera is not opened at all.
// ============================================================================

#define CALL_RING_TIMEOUT_MS 30000UL

void callPageRing();        // doorbell rang (MQTT callback, UI loop)
void callPageOnEnter();
void drawCallPage();         // contentArea
void handleCallTouch();      // every tick
void callPagePostPush(bool contentPushed);
void callPagePushContent();  // data refresh: everything except the button column
void callPageAnswer();
void callPageDecline();

#endif // CALL_PAGE_H
