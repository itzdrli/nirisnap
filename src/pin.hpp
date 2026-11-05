#pragma once

#include <QString>

struct PinOptions {
  int timeoutMs = 0; // Zero starts permanently pinned.
  QString recentId;
  QString monitorName;
};

/** Runs a detached pinned-image layer using the current Nirisnap process. */
[[nodiscard]] int runPinnedCapture(const QString &path,
                                    const PinOptions &options = {});
