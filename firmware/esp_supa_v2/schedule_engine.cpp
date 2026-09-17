#include "schedule_engine.h"

void ScheduleEngine::replace(const ScheduleEntry *entries, uint8_t count) {
  count_ = min(count, Config::MAX_SCHEDULES);
  for (uint8_t i = 0; i < count_; ++i) {
    entries_[i] = entries[i];
  }
  for (uint8_t i = count_; i < Config::MAX_SCHEDULES; ++i) {
    entries_[i] = ScheduleEntry{};
  }
  Serial.printf("[SCHEDULE] Loaded %u schedule(s)\n", count_);
}

ScheduleDecision ScheduleEngine::evaluate(uint32_t nowUnix, bool motorOn,
                                          bool startsAllowed) {
  if (manualBlockUntil_ > 0 && nowUnix >= manualBlockUntil_) {
    manualBlockUntil_ = 0;
  }

  if (activeSequenceId_ >= 0) {
    const ScheduleEntry *active = find(activeSequenceId_);
    if (active == nullptr || !active->valid || !active->enabled ||
        nowUnix < active->startUnix || nowUnix >= active->stopUnix) {
      const int32_t stoppedId = activeSequenceId_;
      activeSequenceId_ = -1;
      return {ScheduleAction::Stop, stoppedId};
    }
    return {};
  }

  if (!startsAllowed || motorOn ||
      (manualBlockUntil_ > 0 && nowUnix < manualBlockUntil_)) {
    return {};
  }

  for (uint8_t i = 0; i < count_; ++i) {
    const ScheduleEntry &entry = entries_[i];
    if (entry.valid && entry.enabled && nowUnix >= entry.startUnix &&
        nowUnix < entry.stopUnix) {
      activeSequenceId_ = entry.sequenceId;
      return {ScheduleAction::Start, entry.sequenceId};
    }
  }

  return {};
}

void ScheduleEngine::cancelActive(bool blockRemainingWindow) {
  if (activeSequenceId_ < 0) {
    return;
  }

  if (blockRemainingWindow) {
    const ScheduleEntry *active = find(activeSequenceId_);
    if (active != nullptr) {
      manualBlockUntil_ = active->stopUnix;
    }
  }
  activeSequenceId_ = -1;
}

uint32_t ScheduleEngine::manualBlockUntil() const {
  return manualBlockUntil_;
}

void ScheduleEngine::setManualBlockUntil(uint32_t value) {
  manualBlockUntil_ = value;
}

int32_t ScheduleEngine::activeSequenceId() const {
  return activeSequenceId_;
}

uint8_t ScheduleEngine::count() const {
  return count_;
}

const ScheduleEntry *ScheduleEngine::find(int32_t sequenceId) const {
  for (uint8_t i = 0; i < count_; ++i) {
    if (entries_[i].sequenceId == sequenceId) {
      return &entries_[i];
    }
  }
  return nullptr;
}
