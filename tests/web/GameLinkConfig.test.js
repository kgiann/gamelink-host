import { flushPromises, mount } from '@vue/test-utils'
import { afterEach, describe, expect, it, vi } from 'vitest'

vi.mock('../../src_assets/common/assets/web/Navbar.vue', () => ({
  default: { template: '<div />' },
}))
vi.mock('../../src_assets/common/assets/web/fetch_utils', () => ({
  apiFetch: vi.fn(async () => ({ status: 200 })),
}))

import Config from '../../src_assets/common/assets/web/Config.vue'
import GameLink from '../../src_assets/common/assets/web/configs/tabs/GameLink.vue'
import configTabs from '../../src_assets/common/assets/web/configs/config_tabs.json'
import { apiFetch } from '../../src_assets/common/assets/web/fetch_utils'

const gamelinkTab = configTabs.find(tab => tab.id === 'gamelink')

/**
 * @brief Mount the GameLink tab with real checkboxes.
 *
 * @param {object} config Configuration values.
 * @returns {import('@vue/test-utils').VueWrapper} Mounted tab.
 */
function mountTab(config) {
  return mount(GameLink, {
    props: { platform: 'windows', config },
    global: { mocks: { $t: key => key } },
  })
}

afterEach(() => {
  vi.unstubAllGlobals()
  vi.clearAllMocks()
})

describe('GameLink configuration tab', () => {
  it('is the first tab and holds every gamelink_ option with the host defaults', () => {
    expect(configTabs[0].id).toBe('gamelink')
    expect(Object.keys(gamelinkTab.options).sort()).toEqual([
      'gamelink_actions',
      'gamelink_focus_steam',
      'gamelink_hide_cursor',
      'gamelink_hide_taskbar',
      'gamelink_keep_focus',
      'gamelink_pad_swap_face_buttons',
      'gamelink_quit_timeout',
      'gamelink_sleep_delay',
      'gamelink_sleep_on_disconnect',
      'gamelink_virtual_display',
    ])
    expect(gamelinkTab.options.gamelink_sleep_delay).toBe(30)
    expect(gamelinkTab.options.gamelink_quit_timeout).toBe(10)
    for (const key of ['gamelink_hide_cursor', 'gamelink_hide_taskbar', 'gamelink_focus_steam', 'gamelink_keep_focus',
      'gamelink_sleep_on_disconnect', 'gamelink_virtual_display']) {
      expect(gamelinkTab.options[key]).toBe('enabled')
    }
    expect(gamelinkTab.options.gamelink_pad_swap_face_buttons).toBe('disabled')
    expect(gamelinkTab.options.gamelink_actions).toBe('enabled')
  })

  it('no longer offers the pre-release notification option', () => {
    expect(configTabs.some(tab => 'notify_pre_releases' in tab.options)).toBe(false)
  })

  it('binds each option and shows its default', async () => {
    const config = { ...structuredClone(gamelinkTab.options), gamepad_driver: 'all' }
    const wrapper = mountTab(config)

    for (const key of ['gamelink_hide_cursor', 'gamelink_hide_taskbar', 'gamelink_focus_steam', 'gamelink_keep_focus',
      'gamelink_sleep_on_disconnect', 'gamelink_pad_swap_face_buttons', 'gamelink_virtual_display', 'gamelink_actions']) {
      const input = wrapper.get(`#${key}`)
      expect(input.element.checked).toBe(gamelinkTab.options[key] === 'enabled')
      await input.setValue(true)
      expect(config[key]).toBe('enabled')
      await input.setValue(false)
      expect(config[key]).toBe('disabled')
    }
    expect(wrapper.text()).toContain('_common.disabled_def_cbox')
    expect(wrapper.text()).toContain('_common.enabled_def_cbox')

    await wrapper.get('#gamelink_sleep_delay').setValue('45')
    expect(String(config.gamelink_sleep_delay)).toBe('45')
    await wrapper.get('#gamelink_quit_timeout').setValue('20')
    expect(String(config.gamelink_quit_timeout)).toBe('20')
  })

  it('shows the virtual display and host actions as off by default away from Windows', () => {
    const wrapper = mount(GameLink, {
      props: { platform: 'linux', config: { ...structuredClone(gamelinkTab.options), gamelink_virtual_display: 'disabled' } },
      global: { mocks: { $t: key => key } },
    })
    const label = wrapper.get('label[for="gamelink_virtual_display"]')
    expect(label.text()).toContain('_common.disabled_def_cbox')
    expect(wrapper.get('label[for="gamelink_actions"]').text()).toContain('_common.disabled_def_cbox')
    expect(wrapper.get('#gamelink_pads').element.checked).toBe(false)
  })

  it('counts an unset gamepad driver as GameLink pads on Windows', () => {
    const config = structuredClone(gamelinkTab.options)
    const wrapper = mountTab(config)

    expect(wrapper.get('#gamelink_pads').element.checked).toBe(true)
  })

  it('turns GameLink pads on and off through gamepad_driver', async () => {
    const config = { ...structuredClone(gamelinkTab.options), gamepad_driver: 'gamelink' }
    const wrapper = mountTab(config)
    const pads = wrapper.get('#gamelink_pads')

    expect(pads.element.checked).toBe(true)
    await pads.setValue(false)
    expect(config.gamepad_driver).toBe('all')
    await pads.setValue(true)
    expect(config.gamepad_driver).toBe('gamelink')
  })

  it('links to the related Input and Audio/Video options', () => {
    const wrapper = mountTab({ ...structuredClone(gamelinkTab.options), gamepad_driver: 'virtualhid' })
    const links = wrapper.findAll('a').map(a => a.attributes('href'))

    expect(wrapper.get('#gamelink_pads').element.checked).toBe(false)
    expect(links).toEqual(['/config#gamepad', '/config#dd_configuration_option'])
  })
})

describe('configuration page', () => {
  it('opens on the GameLink tab and saves only values that differ from the defaults', async () => {
    vi.stubGlobal('fetch', vi.fn(async () => ({
      json: async () => ({ platform: 'windows', version: '0.0.0-abcdef1', gamelink_hide_cursor: 'disabled', gamepad_driver: 'gamelink' }),
    })))
    const wrapper = mount(Config, {
      global: {
        mocks: { $t: key => key },
        stubs: { General: true, Inputs: true, AudioVideo: true, Network: true, Files: true, Advanced: true, ContainerEncoders: true },
      },
    })
    await flushPromises()

    expect(wrapper.vm.currentTab).toBe('gamelink')
    expect(wrapper.get('.config-nav .nav-link').text()).toContain('config.category_gamelink')
    expect(wrapper.find('#gamelink_hide_cursor').exists()).toBe(true)

    await wrapper.vm.save()
    const body = JSON.parse(apiFetch.mock.calls[0][1].body)
    expect(body.gamelink_hide_cursor).toBe('disabled')
    expect(body).not.toHaveProperty('gamelink_hide_taskbar')
    expect(body).not.toHaveProperty('gamelink_virtual_display')
    expect(body).not.toHaveProperty('gamelink_sleep_delay')
    expect(body).not.toHaveProperty('version')
    wrapper.unmount()
  })

  it('uses the platform defaults for the GameLink tab away from Windows', async () => {
    vi.stubGlobal('fetch', vi.fn(async () => ({
      json: async () => ({ platform: 'linux', version: '0.0.0-abcdef1', gamelink_virtual_display: 'enabled' }),
    })))
    const wrapper = mount(Config, {
      global: {
        mocks: { $t: key => key },
        stubs: { General: true, Inputs: true, AudioVideo: true, Network: true, Files: true, Advanced: true, ContainerEncoders: true },
      },
    })
    await flushPromises()

    await wrapper.vm.save()
    const body = JSON.parse(apiFetch.mock.calls[0][1].body)
    expect(body.gamelink_virtual_display).toBe('enabled')
    expect(body).not.toHaveProperty('gamelink_hide_cursor')
    wrapper.unmount()
  })
})
