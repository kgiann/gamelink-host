import configTabs from './configs/config_tabs.json'

/** @brief Defaults of the GameLink configuration tab, the values the host uses on Windows for unset options. */
export const gamelinkDefaults = configTabs.find(tab => tab.id === 'gamelink').options;

/**
 * @brief The GameLink tab defaults for a platform: the virtual display and host actions are on by default only on
 * Windows.
 *
 * @param {?string} platform Host platform from `/api/config`; unknown counts as Windows.
 * @return {object} Option defaults.
 */
export function gamelinkDefaultsFor(platform) {
  if (!platform || platform === 'windows') {
    return gamelinkDefaults;
  }
  return { ...gamelinkDefaults, gamelink_virtual_display: 'disabled', gamelink_actions: 'disabled' };
}

/**
 * @brief Give the configuration page's GameLink tab the defaults of the host's platform.
 *
 * @param {object[]} tabs The page's own copy of the configuration tabs; changed in place.
 * @param {string} platform Host platform.
 */
export function applyGamelinkPlatformDefaults(tabs, platform) {
  const tab = tabs.find(t => t.id === 'gamelink');
  if (tab) {
    tab.options = { ...gamelinkDefaultsFor(platform) };
  }
}

/**
 * @brief Whether client controllers become GameLink pads: `gamepad_driver = gamelink`, or unset on Windows.
 *
 * @param {object} config Values from `/api/config` or the configuration page.
 * @param {?string} platform Host platform.
 * @return {boolean} Whether GameLink pads are on.
 */
export function gamelinkPadsOn(config, platform) {
  const driver = config?.gamepad_driver;
  return driver === 'gamelink' || (!driver && platform === 'windows');
}

/**
 * @brief Read a boolean config option the way the host does, falling back to the platform's GameLink default.
 *
 * @param {object} config Values from `/api/config`.
 * @param {string} key Option name.
 * @return {boolean} Whether the option is on.
 */
export function isOptionOn(config, key) {
  const value = config?.[key] ?? gamelinkDefaultsFor(config?.platform)[key];
  return value === true || value === 'enabled' || value === 'true' || value === 'on' || value === 'yes' || value === 1 || value === '1';
}

/**
 * @brief GameLink features shown on the home tab, with whether each is on.
 *
 * @param {object} config Values from `/api/config`.
 * @return {{id: string, labelKey: string, params?: object, on: boolean}[]} Features in display order.
 */
export function gamelinkFeatures(config) {
  const sleepDelay = Number(config?.gamelink_sleep_delay ?? gamelinkDefaults.gamelink_sleep_delay);
  return [
    { id: 'cursor', labelKey: 'gamelink.feature_cursor', on: isOptionOn(config, 'gamelink_hide_cursor') },
    { id: 'taskbar', labelKey: 'gamelink.feature_taskbar', on: isOptionOn(config, 'gamelink_hide_taskbar') },
    { id: 'steam_focus', labelKey: 'gamelink.feature_steam_focus', on: isOptionOn(config, 'gamelink_focus_steam') },
    { id: 'keep_focus', labelKey: 'gamelink.feature_keep_focus', on: isOptionOn(config, 'gamelink_keep_focus') },
    {
      id: 'sleep',
      labelKey: 'gamelink.feature_sleep',
      params: { seconds: Number.isFinite(sleepDelay) ? sleepDelay : 30 },
      on: isOptionOn(config, 'gamelink_sleep_on_disconnect'),
    },
    { id: 'pad', labelKey: 'gamelink.feature_pad', on: gamelinkPadsOn(config, config?.platform) },
    { id: 'virtual_display', labelKey: 'gamelink.feature_virtual_display', on: isOptionOn(config, 'gamelink_virtual_display') },
    { id: 'actions', labelKey: 'gamelink.feature_actions', on: isOptionOn(config, 'gamelink_actions') },
  ];
}
