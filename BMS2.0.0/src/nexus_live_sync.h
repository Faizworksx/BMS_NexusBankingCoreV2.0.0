#ifndef NEXUS_LIVE_SYNC_H
#define NEXUS_LIVE_SYNC_H

#include <vector>
#include <string>

#ifdef USE_MYSQL

void initLiveSync();
void initializeLiveSync();
void stopLiveSync();
void checkAndSyncChanges();
void notifyLiveDataModified(const std::vector<std::string>& files);

#else

inline void initLiveSync() {}
inline void initializeLiveSync() {}
inline void stopLiveSync() {}
inline void checkAndSyncChanges() {}
inline void notifyLiveDataModified(const std::vector<std::string>& files) { (void)files; }

#endif  // USE_MYSQL

#endif  // NEXUS_LIVE_SYNC_H
