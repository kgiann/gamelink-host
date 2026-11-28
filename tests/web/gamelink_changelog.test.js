import { readFileSync } from 'node:fs'
import { dirname, resolve } from 'node:path'
import { fileURLToPath } from 'node:url'
import { describe, expect, it } from 'vitest'

import {
  changelog,
  parseChangelog,
  renderChangelogMarkdown,
} from '../../src_assets/common/assets/web/gamelink_changelog.js'

const projectRoot = resolve(dirname(fileURLToPath(import.meta.url)), '../..')

describe('parseChangelog', () => {
  it('splits groups and entries, skipping the title and intro', () => {
    const groups = parseChangelog([
      '# Changelog',
      '',
      'Intro text.',
      '',
      '## [main]',
      '',
      '### Newest change',
      '- First point',
      '  continued.',
      '',
      '### Older change',
      '- Second point',
      '## 2026.1',
      '### Released change',
      'Body\r',
    ].join('\n'))

    expect(groups).toEqual([
      {
        name: 'main',
        entries: [
          { title: 'Newest change', body: '- First point\n  continued.' },
          { title: 'Older change', body: '- Second point' },
        ],
      },
      { name: '2026.1', entries: [{ title: 'Released change', body: 'Body' }] },
    ])
  })

  it('ignores entries before the first group and groups without entries', () => {
    expect(parseChangelog('### Orphan\ntext\n## Empty\n')).toEqual([])
  })

  it.each([null, undefined, ''])('returns no groups for %s', markdown => {
    expect(parseChangelog(markdown)).toEqual([])
  })
})

describe('renderChangelogMarkdown', () => {
  it('renders lists and inline code', () => {
    const html = renderChangelogMarkdown('- Uses `gamepad = auto`')
    expect(html).toContain('<li>')
    expect(html).toContain('<code>gamepad = auto</code>')
  })

  it('renders nothing for an empty body', () => {
    expect(renderChangelogMarkdown('')).toBe('')
    expect(renderChangelogMarkdown(undefined)).toBe('')
  })
})

describe('bundled changelog', () => {
  it('is the repository CHANGELOG.md, newest entry first', () => {
    const source = readFileSync(resolve(projectRoot, 'CHANGELOG.md'), 'utf8')
    const firstEntry = /^### +(.+?)\s*$/m.exec(source)[1]

    expect(changelog.length).toBeGreaterThan(0)
    expect(changelog[0].entries[0].title).toBe(firstEntry)
    expect(changelog).toEqual(parseChangelog(source))
  })
})
