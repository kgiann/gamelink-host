import { flushPromises, mount } from '@vue/test-utils'
import { afterEach, describe, expect, it, vi } from 'vitest'

vi.mock('../../src_assets/common/assets/web/fetch_utils', () => ({
  apiFetch: vi.fn(),
}))

import GameLinkPermissions from '../../src_assets/common/assets/web/GameLinkPermissions.vue'
import en from '../../src_assets/common/assets/web/public/assets/locale/en.json'
import { apiFetch } from '../../src_assets/common/assets/web/fetch_utils'

const available = ['status', 'sleep', 'cancel_sleep', 'quit_game', 'focus_steam', 'close_window', 'steam_library', 'steam_launch', 'take_over']

/**
 * @brief Translate with the English catalogue, falling back to the key like vue-i18n does.
 *
 * @param {string} key Message key.
 * @param {object} [params] Named parameters.
 * @return {string} Message.
 */
function $t(key, params = {}) {
  const message = key.split('.').reduce((node, part) => node?.[part], en)
  return typeof message === 'string' ? message.replace(/\{(\w+)\}/g, (_, name) => params[name]) : key
}

/**
 * @brief A permissions answer from the host.
 *
 * @param {object} fields Fields to override.
 * @return {object} Answer.
 */
function answer(fields = {}) {
  return { status: true, enabled: true, valid: true, available, clients: {}, default: [], warnings: [], ...fields }
}

/**
 * @brief Mount the card over a host that answers GET with @p file.
 *
 * @param {object} file GET answer.
 * @param {object[]} clients Paired clients.
 * @return {Promise<import('@vue/test-utils').VueWrapper>} Mounted card.
 */
async function mountCard(file, clients = []) {
  vi.stubGlobal('fetch', vi.fn(async url => {
    expect(url).toBe('./api/gamelink/permissions')
    return { statusText: 'OK', json: async () => file }
  }))
  const wrapper = mount(GameLinkPermissions, {
    props: { clients },
    global: { mocks: { $t } },
  })
  await flushPromises()
  return wrapper
}

/**
 * @brief Make the next POST answer with @p body.
 *
 * @param {object} body Answer.
 */
function postAnswers(body) {
  apiFetch.mockResolvedValueOnce({ statusText: 'Bad Request', json: async () => body })
}

/**
 * @brief Body of the last POST.
 *
 * @return {object} Parsed body.
 */
function lastPost() {
  const [url, options] = apiFetch.mock.calls.at(-1)
  expect(url).toBe('./api/gamelink/permissions')
  expect(options.method).toBe('POST')
  expect(options.headers['Content-Type']).toBe('application/json')
  return JSON.parse(options.body)
}

const clients = [
  { name: 'GameLink - Apple TV', uuid: 'uuid-tv' },
  { name: 'iPhone - GameLink', uuid: 'uuid-phone' },
  { name: 'Mac', uuid: 'uuid-mac' },
]

afterEach(() => {
  vi.useRealTimers()
  vi.unstubAllGlobals()
  vi.clearAllMocks()
})

describe('GameLink permissions card', () => {
  it('lists the default, every paired client and entries of clients that are not paired', async () => {
    const wrapper = await mountCard(answer({
      clients: { 'GameLink - Apple TV': ['all'], 'uuid-phone': ['status', 'sleep'], 'Old iPad': ['status'] },
      default: ['status'],
    }), clients)

    const rows = wrapper.findAll('li')
    expect(rows.map(row => row.attributes('data-test'))).toEqual([
      'row-default', 'row-client-uuid-tv', 'row-client-uuid-phone', 'row-client-uuid-mac', 'row-entry-Old iPad',
    ])
    expect(rows[0].text()).toContain('Other devices')
    expect(rows[0].text()).toContain('Default')
    expect(rows[0].text()).toContain('nothing is allowed until granted')

    // Matched by name, "Everything" on: every switch checked and locked.
    const tv = wrapper.get('[data-test="row-client-uuid-tv"]')
    expect(tv.get('#gamelink-permission-1-all').element.checked).toBe(true)
    expect(tv.get('#gamelink-permission-1-sleep').element.checked).toBe(true)
    expect(tv.get('#gamelink-permission-1-sleep').element.disabled).toBe(true)
    expect(tv.find('[data-test="reset"]').exists()).toBe(true)

    // Matched by UUID.
    expect(wrapper.get('#gamelink-permission-2-sleep').element.checked).toBe(true)
    expect(wrapper.get('#gamelink-permission-2-quit_game').element.checked).toBe(false)

    // No entry: shows the default and says so.
    const mac = wrapper.get('[data-test="row-client-uuid-mac"]')
    expect(mac.text()).toContain('Uses the default')
    expect(mac.find('[data-test="reset"]').exists()).toBe(false)
    expect(wrapper.get('#gamelink-permission-3-status').element.checked).toBe(true)
    expect(wrapper.get('#gamelink-permission-3-sleep').element.checked).toBe(false)

    const old = wrapper.get('[data-test="row-entry-Old iPad"]')
    expect(old.text()).toContain('Not paired')
    expect(old.find('[data-test="forget"]').exists()).toBe(true)
  })

  it('shows readable labels and help, grouped, with unknown permissions under Other', async () => {
    const wrapper = await mountCard(answer({ available: [...available, 'teleport'] }))
    const text = wrapper.text()
    for (const label of ['Status and sleep', 'Game control', 'Steam library', 'Other', 'Sleep this PC',
      'Close the focused window, as Alt+F4 does.', 'Start Steam games']) {
      expect(text).toContain(label)
    }
    expect(wrapper.get('label[for="gamelink-permission-0-teleport"]').text()).toBe('teleport')
    expect(wrapper.find('[data-test="api-off"]').exists()).toBe(false)
  })

  it('grants and revokes one permission and shows what the host saved', async () => {
    vi.useFakeTimers()
    const wrapper = await mountCard(answer({ clients: { 'GameLink - Apple TV': ['sleep'] } }), clients.slice(0, 1))

    postAnswers(answer({ clients: { 'GameLink - Apple TV': ['status', 'sleep'] } }))
    await wrapper.get('#gamelink-permission-1-status').setValue(true)
    await flushPromises()
    expect(lastPost()).toEqual({ client: 'GameLink - Apple TV', permissions: ['status', 'sleep'] })
    expect(wrapper.get('#gamelink-permission-1-status').element.checked).toBe(true)
    expect(wrapper.find('[data-test="saved"]').exists()).toBe(true)
    vi.advanceTimersByTime(2000)
    await flushPromises()
    expect(wrapper.find('[data-test="saved"]').exists()).toBe(false)

    postAnswers(answer({ clients: { 'GameLink - Apple TV': ['status'] } }))
    await wrapper.get('#gamelink-permission-1-sleep').setValue(false)
    await flushPromises()
    expect(lastPost()).toEqual({ client: 'GameLink - Apple TV', permissions: ['status'] })
  })

  it('creates an entry by name for a client that used the default', async () => {
    const wrapper = await mountCard(answer({ default: ['status'] }), clients.slice(2))
    postAnswers(answer({ default: ['status'], clients: { Mac: ['status', 'steam_library'] } }))
    await wrapper.get('#gamelink-permission-1-steam_library').setValue(true)
    await flushPromises()
    expect(lastPost()).toEqual({ client: 'Mac', permissions: ['status', 'steam_library'] })
    expect(wrapper.get('[data-test="row-client-uuid-mac"]').text()).not.toContain('Uses the default')
  })

  it('uses the UUID for a client without a name', async () => {
    const wrapper = await mountCard(answer(), [{ name: '', uuid: 'uuid-x' }])
    expect(wrapper.get('[data-test="row-client-uuid-x"]').text()).toContain('Unknown Client')
    postAnswers(answer({ clients: { 'uuid-x': ['status'] } }))
    await wrapper.get('#gamelink-permission-1-status').setValue(true)
    await flushPromises()
    expect(lastPost()).toEqual({ client: 'uuid-x', permissions: ['status'] })
  })

  it('turns Everything on and off', async () => {
    const wrapper = await mountCard(answer({ clients: { Mac: ['status'] } }), clients.slice(2))
    postAnswers(answer({ clients: { Mac: ['all'] } }))
    await wrapper.get('#gamelink-permission-1-all').setValue(true)
    await flushPromises()
    expect(lastPost()).toEqual({ client: 'Mac', permissions: ['all'] })

    postAnswers(answer({ clients: { Mac: [] } }))
    await wrapper.get('#gamelink-permission-1-all').setValue(false)
    await flushPromises()
    expect(lastPost()).toEqual({ client: 'Mac', permissions: [] })
    expect(wrapper.get('#gamelink-permission-1-status').element.checked).toBe(false)
  })

  it('changes the default without naming a client', async () => {
    const wrapper = await mountCard(answer())
    postAnswers(answer({ default: ['status'] }))
    await wrapper.get('#gamelink-permission-0-status').setValue(true)
    await flushPromises()
    expect(lastPost()).toEqual({ permissions: ['status'] })
  })

  it('puts a client back on the default and forgets an unpaired entry', async () => {
    const wrapper = await mountCard(answer({ clients: { Mac: ['status'], 'Old iPad': ['all'] } }), clients.slice(2))

    postAnswers(answer({ clients: { 'Old iPad': ['all'] } }))
    await wrapper.get('[data-test="reset"]').trigger('click')
    await flushPromises()
    expect(lastPost()).toEqual({ client: 'Mac', remove: true })
    expect(wrapper.get('[data-test="row-client-uuid-mac"]').text()).toContain('Uses the default')

    postAnswers(answer())
    await wrapper.get('[data-test="forget"]').trigger('click')
    await flushPromises()
    expect(lastPost()).toEqual({ client: 'Old iPad', remove: true })
    expect(wrapper.find('[data-test="row-entry-Old iPad"]').exists()).toBe(false)
    expect(wrapper.find('[data-test="saved"]').exists()).toBe(false)
  })

  it('reports a refused change and keeps the switches as they were', async () => {
    const wrapper = await mountCard(answer(), clients.slice(2))
    postAnswers({ status: false, error: 'Unknown permission: x' })
    await wrapper.get('#gamelink-permission-1-sleep').setValue(true)
    await flushPromises()
    expect(wrapper.get('[data-test="error"]').text()).toBe('Could not save: Unknown permission: x')
    expect(wrapper.get('#gamelink-permission-1-sleep').element.disabled).toBe(false)
    expect(wrapper.get('#gamelink-permission-1-sleep').element.checked).toBe(false)

    postAnswers({ status: false })
    await wrapper.get('#gamelink-permission-1-sleep').setValue(true)
    await flushPromises()
    expect(wrapper.get('[data-test="error"]').text()).toBe('Could not save: Bad Request')

    postAnswers(answer({ clients: { Mac: ['sleep'] } }))
    await wrapper.get('#gamelink-permission-1-sleep').setValue(true)
    await flushPromises()
    expect(wrapper.find('[data-test="error"]').exists()).toBe(false)
  })

  it('warns when the API is off, the file has problems or cannot be loaded', async () => {
    const off = await mountCard(answer({ enabled: false, warnings: ['ignoring unknown key "note"'] }))
    expect(off.get('[data-test="api-off"]').text()).toContain('Host actions are turned off')
    expect(off.get('[data-test="api-off"] a').attributes('href')).toBe('/config#gamelink')
    expect(off.get('[data-test="warnings"]').text()).toContain('ignoring unknown key "note"')

    const invalid = await mountCard(answer({ valid: false, warnings: ['not valid'] }), clients)
    expect(invalid.get('[data-test="invalid"]').text()).toContain('is not valid')
    expect(invalid.find('[data-test="warnings"]').exists()).toBe(false)
    expect(invalid.findAll('li')).toHaveLength(0)

    const refused = await mountCard({ status: false, error: 'Unauthorized' })
    expect(refused.get('[data-test="error"]').text()).toBe('Could not load the permissions: Unauthorized')

    const empty = await mountCard({ status: false })
    expect(empty.get('[data-test="error"]').text()).toBe('Could not load the permissions: OK')
  })

  it('shows only the default without paired clients', async () => {
    vi.stubGlobal('fetch', vi.fn(async () => ({ json: async () => answer() })))
    const wrapper = mount(GameLinkPermissions, { global: { mocks: { $t } } })
    await flushPromises()
    expect(wrapper.findAll('li').map(row => row.attributes('data-test'))).toEqual(['row-default'])
  })

  it('reloads on demand and stops its timer when unmounted', async () => {
    vi.useFakeTimers()
    const wrapper = await mountCard(answer(), clients.slice(2))
    postAnswers(answer({ clients: { Mac: ['status'] } }))
    await wrapper.get('#gamelink-permission-1-status').setValue(true)
    await flushPromises()
    await wrapper.vm.load()
    expect(fetch).toHaveBeenCalledTimes(2)
    wrapper.unmount()
    expect(vi.getTimerCount()).toBe(0)
  })
})
