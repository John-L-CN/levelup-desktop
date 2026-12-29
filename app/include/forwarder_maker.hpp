//
//  forwarder_maker.hpp
//  Moonlight
//
//  Created by XITRIX on 23/01/2024.
//

#pragma once
#ifndef LEVELUP_ENABLE_WEBRTC
#include <Settings.hpp>
#endif
#include <string>

#ifndef LEVELUP_ENABLE_WEBRTC
int makeForwarder(const Host& host, const App& app, bool add_moonlight_logo = true);
#endif
int makeAppForwarder(const std::string& appName, const std::string& author);
void syncLevelUpLauncherOnStartup(const std::string& launchPath);
