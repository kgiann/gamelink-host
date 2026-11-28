import { describe, expect, it } from 'vitest'

import { parseGameLinkVersion } from '../../src_assets/common/assets/web/gamelink_version.js'

describe('parseGameLinkVersion', () => {
  it('drops the 0.0.0 base of an untagged GameLink build', () => {
    expect(parseGameLinkVersion('0.0.0-b59485bc')).toEqual({ commit: 'b59485bc', base: null, dirty: false, raw: '0.0.0-b59485bc' })
  })

  it('keeps a real base version and flags uncommitted changes', () => {
    expect(parseGameLinkVersion('2026.914.1-B59485BC-dirty')).toEqual({
      commit: 'B59485BC',
      base: '2026.914.1',
      dirty: true,
      raw: '2026.914.1-B59485BC-dirty',
    })
  })

  it('accepts a commit with no base', () => {
    expect(parseGameLinkVersion('-abcdef1')).toMatchObject({ commit: 'abcdef1', base: null })
  })

  it('returns the whole string as the base when there is no commit', () => {
    expect(parseGameLinkVersion(' 2026.914.1 ')).toEqual({ commit: null, base: '2026.914.1', dirty: false, raw: '2026.914.1' })
    expect(parseGameLinkVersion('2026.914.1-dirty')).toMatchObject({ commit: null, base: '2026.914.1', dirty: true })
  })

  it.each([null, undefined, ''])('handles a missing version (%s)', version => {
    expect(parseGameLinkVersion(version)).toEqual({ commit: null, base: null, dirty: false, raw: '' })
  })
})
