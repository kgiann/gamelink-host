<template>
  <div class="card" id="changelog">
    <div class="card-body">
      <div class="d-flex align-items-center justify-content-between gap-3 mb-3">
        <h2 class="h4 mb-0">{{ $t('gamelink.changelog_title') }}</h2>
        <button v-if="hiddenCount > 0 || expanded" type="button" class="btn btn-sm btn-outline-primary"
                @click="expanded = !expanded">
          {{ expanded ? $t('gamelink.changelog_show_less') : $t('gamelink.changelog_show_all', { count: totalCount }) }}
        </button>
      </div>
      <p v-if="totalCount === 0" class="text-muted mb-0">{{ $t('gamelink.changelog_empty') }}</p>
      <div v-else class="gamelink-changelog">
        <template v-for="group in visibleGroups" :key="group.name">
          <div v-if="showGroupNames" class="gamelink-changelog-group">{{ group.name }}</div>
          <section v-for="entry in group.entries" :key="entry.title" class="gamelink-changelog-entry">
            <h3>{{ entry.title }}</h3>
            <div v-html="render(entry.body)"></div>
          </section>
        </template>
      </div>
    </div>
  </div>
</template>

<script>
import { changelog, renderChangelogMarkdown } from './gamelink_changelog'

/**
 * @brief Home-tab card with GameLink's changelog, bundled into the UI at build time.
 *
 * Shows the newest `initialCount` entries; the button expands it to every entry.
 */
export default {
  name: 'ChangelogCard',
  props: {
    /** Parsed changelog groups; defaults to the bundled CHANGELOG.md. */
    groups: {
      type: Array,
      default: () => changelog,
    },
    /** Entries shown before expanding. */
    initialCount: {
      type: Number,
      default: 3,
    },
  },
  data() {
    return { expanded: false }
  },
  computed: {
    totalCount() {
      return this.groups.reduce((sum, group) => sum + group.entries.length, 0)
    },
    hiddenCount() {
      return Math.max(0, this.totalCount - this.initialCount)
    },
    showGroupNames() {
      return this.groups.length > 1
    },
    visibleGroups() {
      if (this.expanded) {
        return this.groups
      }
      let remaining = this.initialCount
      const groups = []
      for (const group of this.groups) {
        if (remaining <= 0) {
          break
        }
        groups.push({ ...group, entries: group.entries.slice(0, remaining) })
        remaining -= group.entries.length
      }
      return groups
    },
  },
  methods: {
    render: renderChangelogMarkdown,
  },
}
</script>
