#ifndef PAGES_H
#define PAGES_H

// ============================================================================
// Pages other than Home and Live: Rooms, Room Detail, Alerts, System, Snapshot.
// Same theme as Home (ui_kit.h): black background, white bordered cards, black and white
// content, red for warnings. Data comes from the hub_data cache, so nothing blocks the UI.
// Buttons live in ui::ButtonPanel sprites (pushed only on change); no full-screen touch layer.
// ============================================================================

// Called by the screen manager when a page is entered (start data requests)
void pagesOnEnter(int screen);
// Called at the start of every content tick (periodic refresh of time-based text)
void pagesTick();

// Content (contentArea) for each page
void drawRoomsPage();
void drawRoomDetailPage();
void drawAlertsPage();
void drawSystemPage();
void drawSnapshotPage();

// Touch handling for each page (currentTouch is in screen coordinates)
void handleRoomsTouch();
void handleRoomDetailTouch();
void handleAlertsTouch();
void handleSystemTouch();
void handleSnapshotTouch();

// Data refresh (same page): push the content without painting over the page's buttons.
// Returns false if the page has no buttons (the caller then does a plain content push).
bool pagesPushContent(int screen);
// After the sprite pushes: buttons, and the snapshot image (drawn straight to the panel).
void pagesPostPush(int screen, bool contentPushed);

// Shared bottom bar for the main pages: Home | Rooms | Alerts | System (pads 3 / 2 / 1 / 0)
void drawNavBotBar();

// Open the Alerts page with one alert selected
void openAlertsAt(int index);

// Open a room's detail page (index into ROOMS, or ROOM_COUNT for the Hub's own sensors)
void openRoomDetail(int roomIndex);

#endif // PAGES_H
