import { mount } from '@vue/test-utils'
import { readFileSync, readdirSync } from 'node:fs'
import { dirname, resolve } from 'node:path'
import { fileURLToPath } from 'node:url'
import { describe, expect, it } from 'vitest'

import Navbar from '../../src_assets/common/assets/web/Navbar.vue'
import NavbarSimple from '../../src_assets/common/assets/web/NavbarSimple.vue'
import ResourceCard from '../../src_assets/common/assets/web/ResourceCard.vue'
import en from '../../src_assets/common/assets/web/public/assets/locale/en.json'

const webRoot = resolve(dirname(fileURLToPath(import.meta.url)), '../../src_assets/common/assets/web')
const globalOptions = {
  mocks: { $t: key => key },
  stubs: {
    Notification: true,
    RouterLink: { props: ['to'], template: '<a :href="to"><slot /></a>' },
    ThemeToggle: true,
  },
}

/**
 * @brief List the web UI's source files, without the public assets.
 *
 * @param {string} directory Directory to search.
 * @returns {string[]} Absolute paths of .vue, .js and .html files.
 */
function sourceFiles(directory) {
  return readdirSync(directory, { withFileTypes: true }).flatMap(entry => {
    const path = resolve(directory, entry.name)
    if (entry.isDirectory()) {
      return entry.name === 'public' ? [] : sourceFiles(path)
    }
    return /\.(vue|js|html)$/.test(entry.name) ? [path] : []
  })
}

describe('GameLink branding', () => {
  it.each([['Navbar', Navbar], ['NavbarSimple', NavbarSimple]])('%s shows the GameLink icon and wordmark', (_name, component) => {
    const wrapper = mount(component, { global: globalOptions })
    const brand = wrapper.get('.gamelink-brand')

    expect(brand.text()).toBe('GameLink')
    expect(brand.get('img').attributes('src')).toMatch(/gamelink-icon-96.*\.png$/)
    expect(wrapper.html()).not.toContain('logo-sunshine')
  })

  it('keeps Featured Apps out of the navbar', () => {
    const wrapper = mount(Navbar, { global: globalOptions })
    const links = wrapper.findAll('a').map(a => a.attributes('href'))

    expect(links).toEqual(expect.arrayContaining(['/', '/pin', '/apps', '/config', '/troubleshooting']))
    expect(links).not.toContain('/featured')
  })

  it('has no upstream website, Discord, discussion or donation links on the welcome card', () => {
    const wrapper = mount(ResourceCard, { global: globalOptions })

    expect(wrapper.find('a').exists()).toBe(false)
    expect(wrapper.text()).toContain('resource_card.legal_desc')
    expect(en.resource_card.legal_desc).toContain('GNU General Public License')
  })

  it('uses the GameLink icon as the favicon', () => {
    const index = readFileSync(resolve(webRoot, 'index.html'), 'utf8')

    expect(index).toContain('./images/gamelink-icon-32.png')
    expect(index).not.toContain('sunshine.ico')
  })

  it('ships only the GameLink tray icons as public images', () => {
    const images = readdirSync(resolve(webRoot, 'public/images')).sort()

    expect(images).toEqual([
      'gamelink-tray-locked.svg',
      'gamelink-tray-pausing.svg',
      'gamelink-tray-playing.svg',
      'gamelink-tray.svg',
    ])
    for (const tray of images.filter(name => name.endsWith('.svg'))) {
      expect(readFileSync(resolve(webRoot, 'public/images', tray), 'utf8')).toContain('data:image/png;base64,')
    }
  })

  it('loads the GameLink colours after the upstream theme', () => {
    const init = readFileSync(resolve(webRoot, 'init.js'), 'utf8')
    const css = readFileSync(resolve(webRoot, 'gamelink.css'), 'utf8')

    expect(init.indexOf("import './gamelink.css'")).toBeGreaterThan(init.indexOf("import './sunshine.css'"))
    expect(css).toContain('--navbar-bg: linear-gradient(135deg, #3a6bc2 0%, #1b377a 100%)')
  })

  it('has no English strings about upstream releases or donations', () => {
    const text = JSON.stringify(en)

    expect(en.config).not.toHaveProperty('notify_pre_releases')
    expect(en.index).not.toHaveProperty('version_latest')
    expect(en.index).not.toHaveProperty('new_stable')
    expect(text).not.toMatch(/LizardByte Website|Discord|GitHub Discussions|pre-release version/i)
  })
})

describe('update lookups', () => {
  it('no web UI source contacts GitHub releases, LizardByte or SunshineStream', () => {
    const offenders = sourceFiles(webRoot).filter(file => {
      const source = readFileSync(file, 'utf8')
      return /api\.github\.com|SunshineStream|LizardByte\/Sunshine|lizardbyte\.dev\/discord|docs\.lizardbyte\.dev|notify_pre_releases/.test(source)
    })

    expect(offenders).toEqual([])
  })
})
