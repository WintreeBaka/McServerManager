#pragma once

#include "core/JsonUtil.h"

namespace mcsm {

/// Removes disposable manager files without touching server data.
///
/// The cleanup scope is deliberately narrow: MCSM cache files, rotated backend
/// logs, temporary files outside the confirmation store, and console logs of
/// stopped servers. Worlds, backups, configuration, plugins and jars are never
/// candidates.
class CleanupService
{
public:
    static Result clean();
};

} // namespace mcsm
