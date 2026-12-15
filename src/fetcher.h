// Background task that does all network fetching, so downloads never freeze
// the screen or touch handling.
#pragma once

void startBackgroundFetcher();
uint32_t fetcherStackFree();  // the fetch task's unused stack at its deepest, in bytes
void requestFetchAll();  // refresh everything soon (after WiFi connects or settings change)
void pauseFetching(uint32_t ms);  // no new fetches for this long (firmware uploads; call again to extend)
void pauseFetchingAndWait(uint32_t ms);  // the same, and waits (up to 20 s) for the fetch in progress to end
void checkFetcherAlive();  // from loop(): restarts if one service's fetch has been stuck for minutes
