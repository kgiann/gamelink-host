import { mount } from '@vue/test-utils'
import { describe, expect, it } from 'vitest'

import HostStatusCard from '../../src_assets/common/assets/web/HostStatusCard.vue'
import {
  applyGamelinkPlatformDefaults,
  gamelinkDefaults,
  gamelinkDefaultsFor,
  gamelinkFeatures,
  gamelinkPadsOn,
  isOptionOn,
} from '../../src_assets/common/assets/web/gamelink_features.js'

/**
 * @brief Mount the status card with translation keys as text.
 *
 * @param {?object} config Values from `/api/config`.
 * @returns {import('@vue/test-utils').VueWrapper} Mounted card.
 */
function mountCard(config) {
  return mount(HostStatusCard, {
    props: { config },
    global: {
      mocks: { $t: (key, params) => params && Object.keys(params).length ? `${key}:${JSON.stringify(params)}` : key },
      stubs: { RouterLink: { props: ['to'], template: '<a :href="to"><slot /></a>' } },
    },
  })
}

describe('gamelink features', () => {
  it('falls back to the GameLink tab defaults for unset options', () => {
    expect(gamelinkDefaults.gamelink_sleep_delay).toBe(30)
    expect(isOptionOn({}, 'gamelink_hide_cursor')).toBe(true)
    expect(isOptionOn(null, 'gamelink_virtual_display')).toBe(true)
    expect(isOptionOn({ platform: 'windows' }, 'gamelink_virtual_display')).toBe(true)
    expect(isOptionOn({ platform: 'linux' }, 'gamelink_virtual_display')).toBe(false)
    expect(isOptionOn({}, 'gamelink_actions')).toBe(true)
    expect(isOptionOn({ platform: 'linux' }, 'gamelink_actions')).toBe(false)
  })

  it('turns the virtual display default off away from Windows only', () => {
    expect(gamelinkDefaultsFor('windows')).toBe(gamelinkDefaults)
    expect(gamelinkDefaultsFor(undefined)).toBe(gamelinkDefaults)
    expect(gamelinkDefaultsFor('macos')).toEqual({ ...gamelinkDefaults, gamelink_virtual_display: 'disabled', gamelink_actions: 'disabled' })

    const tabs = [{ id: 'general', options: {} }, { id: 'gamelink', options: {} }]
    applyGamelinkPlatformDefaults(tabs, 'linux')
    expect(tabs[1].options.gamelink_virtual_display).toBe('disabled')
    expect(tabs[0].options).toEqual({})
    expect(() => applyGamelinkPlatformDefaults([], 'linux')).not.toThrow()
  })

  it('counts GameLink pads as on when chosen, or unset on Windows', () => {
    expect(gamelinkPadsOn({ gamepad_driver: 'gamelink' }, 'linux')).toBe(true)
    expect(gamelinkPadsOn({}, 'windows')).toBe(true)
    expect(gamelinkPadsOn({ gamepad_driver: '' }, 'macos')).toBe(false)
    expect(gamelinkPadsOn({ gamepad_driver: 'all' }, 'windows')).toBe(false)
    expect(gamelinkPadsOn(null, 'windows')).toBe(true)
  })

  it.each([true, 'enabled', 'true', 'on', 'yes', 1, '1'])('reads %s as on', value => {
    expect(isOptionOn({ gamelink_keep_focus: value }, 'gamelink_keep_focus')).toBe(true)
  })

  it.each([false, 'disabled', 'false', 'off', 0, 'nonsense'])('reads %s as off', value => {
    expect(isOptionOn({ gamelink_keep_focus: value }, 'gamelink_keep_focus')).toBe(false)
  })

  it('lists every GameLink feature with its state', () => {
    const features = gamelinkFeatures({
      gamelink_hide_cursor: 'enabled',
      gamelink_hide_taskbar: 'disabled',
      gamelink_focus_steam: 'disabled',
      gamelink_keep_focus: 'disabled',
      gamelink_sleep_on_disconnect: 'enabled',
      gamelink_sleep_delay: '45',
      gamepad_driver: 'gamelink',
      gamelink_virtual_display: 'enabled',
    })

    expect(Object.fromEntries(features.map(f => [f.id, f.on]))).toEqual({
      cursor: true,
      taskbar: false,
      steam_focus: false,
      keep_focus: false,
      sleep: true,
      pad: true,
      virtual_display: true,
      actions: true,
    })
    expect(features.find(f => f.id === 'sleep').params).toEqual({ seconds: 45 })
  })

  it('uses 30 seconds for an unreadable sleep delay', () => {
    const sleep = gamelinkFeatures({ gamelink_sleep_delay: 'soon' }).find(f => f.id === 'sleep')
    expect(sleep.params).toEqual({ seconds: 30 })
  })
})

describe('HostStatusCard', () => {
  it('shows the host name, build commit and features', () => {
    const wrapper = mountCard({
      sunshine_name: 'g1',
      version: '2026.914.1-b59485bc-dirty',
      gamelink_hide_cursor: 'enabled',
      gamepad_driver: 'all',
    })

    expect(wrapper.get('h2').text()).toBe('g1')
    expect(wrapper.get('.gamelink-commit').text()).toBe('b59485bc')
    expect(wrapper.text()).toContain('gamelink.build_dirty')
    expect(wrapper.text()).toContain('gamelink.build_base:{"version":"2026.914.1"}')
    expect(wrapper.get('a').attributes('href')).toBe('/config#gamelink')

    const chips = wrapper.findAll('.gamelink-chip')
    expect(chips).toHaveLength(8)
    expect(chips[0].classes()).not.toContain('is-off')
    expect(chips[0].attributes('title')).toBe('gamelink.feature_on')
    expect(chips[5].text()).toBe('gamelink.feature_pad')
    expect(chips[5].classes()).toContain('is-off')
    expect(chips[5].attributes('title')).toBe('gamelink.feature_off')
  })

  it('shows a version without a commit as it is', () => {
    const wrapper = mountCard({ version: '2026.914.1' })

    expect(wrapper.get('h2').text()).toBe('gamelink.host')
    expect(wrapper.find('.badge').exists()).toBe(false)
    expect(wrapper.text()).toContain('gamelink.version')
    expect(wrapper.get('.gamelink-commit').text()).toBe('2026.914.1')
  })

  it('shows only the name while the config is loading', () => {
    const wrapper = mountCard(null)

    expect(wrapper.get('h2').text()).toBe('gamelink.host')
    expect(wrapper.find('.gamelink-commit').exists()).toBe(false)
    expect(wrapper.find('.gamelink-chip').exists()).toBe(false)
  })
})
