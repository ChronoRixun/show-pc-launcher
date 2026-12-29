#pragma once

namespace property_keys
{
    constexpr auto SHORTCUT_CREATED = "launcher-shortcut-created";
    constexpr auto START_MENU_SHORTCUT_CREATED = "launcher-start-menu-shortcut-created";
    constexpr auto AUTO_SHORTCUTS = "launcher-auto-shortcuts";
    constexpr auto OFFLINE_MODE = "launcher-offline-mode";
    constexpr auto MINIMIZE_ON_PLAY = "launcher-minimize-on-play";
    constexpr auto MINIMIZE_TO_TRAY = "launcher-minimize-to-tray";
    constexpr auto UPDATE_CHANNEL = "launcher-update-channel";
    constexpr auto LANGUAGE = "launcher-language";
    constexpr auto LAST_GAME = "launcher-last-game";
    // Settings > Launcher > Developer: the Head-to-head test page (off unless set; always on in a test instance).
    constexpr auto DEVELOPER_VERSUS = "launcher-developer-versus";
    constexpr auto UNPACKER = "show23-unpacker";
    constexpr auto UNPACKER_CONSENT = "show23-unpacker-consent";
    constexpr auto PLAYER_NAME = "show23-player-name";
    // The original spelling of an adjusted name, cleared when the player saves a name.
    constexpr auto PLAYER_NAME_REPLACED = "show23-player-name-replaced";
    constexpr auto CARDS_OFFERED = "show23-cards-offered";
    constexpr auto RESOLUTION = "show23-resolution";
    constexpr auto SHOW26_RENDER_SIZE = "show26-render-size";
    constexpr auto FULLSCREEN = "show23-fullscreen";
    constexpr auto INSTALL = "show23-install";
    // Settings > Game: share the running game with the Discord app on this PC (on unless "false").
    constexpr auto DISCORD_PRESENCE = "launcher-discord-presence";
    // The one-time Discord presence notice, remembered as "dismissed" once the player closes it.
    constexpr auto DISCORD_PRESENCE_NOTICE = "launcher-discord-presence-notice";
    // Independent "Play online" switches, on unless saved as "false".
    constexpr auto SHOW23_PLAY_ONLINE = "show23-play-online";
    constexpr auto SHOW24_PLAY_ONLINE = "show24-play-online";
    // Set once when this launcher version first starts; keeps an older install's switch off.
    constexpr auto SHOW24_PLAY_ONLINE_DEFAULT = "show24-play-online-default";
}
