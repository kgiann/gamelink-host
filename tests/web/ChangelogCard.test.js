import { mount } from '@vue/test-utils'
import { describe, expect, it } from 'vitest'

import ChangelogCard from '../../src_assets/common/assets/web/ChangelogCard.vue'

const groups = [
  { name: 'main', entries: [
    { title: 'Fourth', body: '- uses `code`' },
    { title: 'Third', body: 'text' },
  ] },
  { name: '2026.1', entries: [
    { title: 'Second', body: 'text' },
    { title: 'First', body: 'text' },
  ] },
  { name: '2025.1', entries: [{ title: 'Zeroth', body: 'text' }] },
]

/**
 * @brief Mount the changelog card with translation keys as text.
 *
 * @param {object} props Component props.
 * @returns {import('@vue/test-utils').VueWrapper} Mounted card.
 */
function mountCard(props) {
  return mount(ChangelogCard, {
    props,
    global: { mocks: { $t: (key, params) => params ? `${key}:${JSON.stringify(params)}` : key } },
  })
}

describe('ChangelogCard', () => {
  it('shows the newest entries first, across groups, and expands to all', async () => {
    const wrapper = mountCard({ groups, initialCount: 3 })
    const titles = () => wrapper.findAll('h3').map(h => h.text())

    expect(titles()).toEqual(['Fourth', 'Third', 'Second'])
    expect(wrapper.findAll('.gamelink-changelog-group').map(g => g.text())).toEqual(['main', '2026.1'])
    expect(wrapper.find('code').text()).toBe('code')

    const button = wrapper.get('button')
    expect(button.text()).toBe('gamelink.changelog_show_all:{"count":5}')
    await button.trigger('click')
    expect(titles()).toEqual(['Fourth', 'Third', 'Second', 'First', 'Zeroth'])
    expect(button.text()).toBe('gamelink.changelog_show_less')

    await button.trigger('click')
    expect(titles()).toHaveLength(3)
  })

  it('hides the button and group names when everything fits in one group', () => {
    const wrapper = mountCard({ groups: [groups[0]], initialCount: 3 })

    expect(wrapper.find('button').exists()).toBe(false)
    expect(wrapper.find('.gamelink-changelog-group').exists()).toBe(false)
    expect(wrapper.findAll('h3')).toHaveLength(2)
  })

  it('says so when there are no entries', () => {
    const wrapper = mountCard({ groups: [] })

    expect(wrapper.text()).toContain('gamelink.changelog_empty')
    expect(wrapper.find('.gamelink-changelog').exists()).toBe(false)
  })

  it('defaults to the bundled changelog', () => {
    const wrapper = mountCard({})

    expect(wrapper.findAll('h3').length).toBe(3)
  })
})
