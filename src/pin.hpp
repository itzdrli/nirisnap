#pragma once

#include <QRect>
#include <QString>

/** Runs a detached pinned-image layer using the current Nirisnap process. */
[[nodiscard]] int runPinnedCapture(const QString &path,
                                   const QRect &initialGeometry = {},
                                   const QString &screenName = {});
