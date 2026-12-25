#pragma once

#include "core/MemberAudioHub.h"
#include "config/ConfigManager.h"

namespace oopz {

void RegisterOopzMemberSource(MemberAudioHub* hub, ConfigManager* config);
void RegisterOopzMixSource(MemberAudioHub* hub, ConfigManager* config);

} // namespace oopz
