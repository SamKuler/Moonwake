#pragma once
#include "SystemNowPlayingService.h"

@class NSXPCListenerEndpoint;
std::unique_ptr<SystemPlayerAdapter> createPrivateSystemPlayer (NSXPCListenerEndpoint* endpoint = nullptr,
                                                              std::unique_ptr<SystemPlayerAdapter> players = {});
