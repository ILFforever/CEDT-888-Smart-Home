#ifndef HOME_PAGE_H
#define HOME_PAGE_H

// ============================================================================
// Landing page (SCREEN_HOME), Live-page style:
//   left card : status pill, hub environment tiles, room strip, latest alerts
//   right     : Front Door card + action button column (Live, Lock, Unlock, Rooms, Alerts, System)
// The button column is a ui::ButtonPanel sprite: pushed only when it changes.
// ============================================================================

void homeOnEnter();
void drawHomeContent();               // contentArea, full redraw (on data change only)
void handleHomeTouch();               // every tick
void homePostPush(bool contentPushed); // after the sprite pushes: buttons, lock feedback
void homePushContent();               // data refresh: push the data areas only (not the buttons)

#endif // HOME_PAGE_H
