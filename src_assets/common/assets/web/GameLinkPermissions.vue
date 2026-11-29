<template>
  <div class="card my-4" id="gamelink-permissions">
    <div class="card-body">
      <h2 id="permissions" class="mb-3">{{ $t('gamelink_permissions.title') }}</h2>
      <p>{{ $t('gamelink_permissions.desc') }}</p>
      <div class="alert alert-warning" v-if="file && !file.enabled" data-test="api-off">
        <alert-triangle :size="18" class="icon"></alert-triangle>
        {{ $t('gamelink_permissions.api_off') }}
        <a href="/config#gamelink">{{ $t('gamelink_permissions.api_off_link') }}</a>
      </div>
      <div class="alert alert-danger" v-if="file && !file.valid" data-test="invalid">
        <alert-circle :size="18" class="icon"></alert-circle>
        {{ $t('gamelink_permissions.invalid') }}
      </div>
      <div class="alert alert-warning" v-else-if="file && file.warnings.length" data-test="warnings">
        {{ $t('gamelink_permissions.warnings') }}
        <ul class="mb-0">
          <li v-for="warning in file.warnings" :key="warning">{{ warning }}</li>
        </ul>
      </div>
      <div class="alert alert-danger" v-if="error" data-test="error">
        <alert-circle :size="18" class="icon"></alert-circle>
        {{ error }}
      </div>
    </div>
    <ul class="list-group list-group-flush" v-if="file && file.valid">
      <li v-for="(row, index) in rows" :key="row.id" class="list-group-item py-3" :data-test="'row-' + row.id">
        <div class="d-flex align-items-center flex-wrap gap-2 mb-2">
          <strong>{{ row.label }}</strong>
          <span v-if="row.kind === 'default'" class="badge text-bg-secondary">{{ $t('gamelink_permissions.default_badge') }}</span>
          <span v-else-if="row.kind === 'unpaired'" class="badge text-bg-warning">{{ $t('gamelink_permissions.not_paired') }}</span>
          <span v-else-if="!row.own" class="badge text-bg-light">{{ $t('gamelink_permissions.uses_default') }}</span>
          <span v-if="savedId === row.id" class="text-success small" data-test="saved">
            <check :size="14" class="icon"></check>{{ $t('gamelink_permissions.saved') }}
          </span>
          <button v-if="row.kind === 'paired' && row.own" class="btn btn-outline-secondary btn-sm ms-auto"
                  :disabled="busy" @click="remove(row)" data-test="reset">
            {{ $t('gamelink_permissions.reset') }}
          </button>
          <button v-if="row.kind === 'unpaired'" class="btn btn-outline-danger btn-sm ms-auto"
                  :disabled="busy" @click="remove(row)" data-test="forget">
            <trash-2 :size="16" class="icon"></trash-2>
            {{ $t('gamelink_permissions.forget') }}
          </button>
        </div>
        <div class="form-text mt-0 mb-2" v-if="row.kind === 'default'">{{ $t('gamelink_permissions.default_desc') }}</div>
        <div class="form-text mt-0 mb-2" v-else-if="row.kind === 'unpaired'">{{ $t('gamelink_permissions.not_paired_desc') }}</div>
        <div class="form-check form-switch mb-2">
          <input class="form-check-input" type="checkbox" role="switch" :id="inputId(index, 'all')"
                 :checked="row.all" :disabled="busy" @change="toggle(row, 'all', $event.target)">
          <label class="form-check-label" :for="inputId(index, 'all')">{{ $t('gamelink_permissions.all') }}</label>
          <div class="form-text mt-0">{{ $t('gamelink_permissions.all_desc') }}</div>
        </div>
        <div class="row g-3">
          <div class="col-md-4" v-for="group in groups" :key="group.id">
            <div class="text-uppercase small text-muted fw-semibold mb-1">{{ group.label }}</div>
            <div class="form-check form-switch mb-1" v-for="permission in group.permissions" :key="permission">
              <input class="form-check-input" type="checkbox" role="switch" :id="inputId(index, permission)"
                     :checked="row.all || row.permissions.includes(permission)" :disabled="busy || row.all"
                     @change="toggle(row, permission, $event.target)">
              <label class="form-check-label" :for="inputId(index, permission)">{{ labelOf(permission) }}</label>
              <div class="form-text mt-0">{{ helpOf(permission) }}</div>
            </div>
          </div>
        </div>
      </li>
    </ul>
  </div>
</template>

<script>
import { AlertCircle, AlertTriangle, Check, Trash2 } from '@lucide/vue'
import { apiFetch } from './fetch_utils'

/** @brief Permission groups in display order; names the host adds later fall into "Other". */
const permissionGroups = [
  { id: 'host', permissions: ['status', 'sleep', 'cancel_sleep'] },
  { id: 'game', permissions: ['quit_game', 'focus_steam', 'close_window', 'take_over'] },
  { id: 'steam', permissions: ['steam_library', 'steam_launch'] },
]

/**
 * @brief Card on the Troubleshooting page that grants and revokes each paired client's GameLink host actions
 * permissions, stored by the host in `gamelink_permissions.json`.
 *
 * Paired clients use their entry by UUID, else by name, else the default, as the host does. A change creates or
 * updates the entry it shows (by name for a client without one) and applies at once. Entries of clients that are not
 * paired are kept and listed until forgotten.
 */
export default {
  components: { AlertCircle, AlertTriangle, Check, Trash2 },
  props: {
    /** Paired clients from `/api/clients/list`, with `name` and `uuid`. */
    clients: { type: Array, default: () => [] },
  },
  data() {
    return {
      file: null,
      error: '',
      busy: false,
      savedId: '',
      savedTimer: null,
    }
  },
  computed: {
    /**
     * @brief Groups with labels, plus an "Other" group for permissions this page does not know yet.
     *
     * @return {{id: string, label: string, permissions: string[]}[]} Groups.
     */
    groups() {
      const known = new Set(permissionGroups.flatMap(group => group.permissions))
      const result = permissionGroups.map(group => ({ ...group, label: this.$t(`gamelink_permissions.group_${group.id}`) }))
      const other = (this.file?.available || []).filter(name => !known.has(name))
      if (other.length) {
        result.push({ id: 'other', label: this.$t('gamelink_permissions.group_other'), permissions: other })
      }
      return result
    },
    /**
     * @brief Rows to show: the default, every paired client, then entries of clients that are not paired.
     *
     * Each row has `key` (the file entry it writes; null for the default), `own` (whether it has its own entry),
     * `permissions` (names) and `all`.
     *
     * @return {object[]} Rows.
     */
    rows() {
      const entries = this.file?.clients || {}
      const fallback = this.file?.default || []
      const used = new Set()
      const row = (fields, permissions) => ({ ...fields, permissions, all: permissions.includes('all') })

      const result = [row({ id: 'default', kind: 'default', key: null, own: true, label: this.$t('gamelink_permissions.default') }, fallback)]
      for (const client of this.clients) {
        const key = [client.uuid, client.name].find(candidate => candidate && Object.hasOwn(entries, candidate))
        if (key) {
          used.add(key)
        }
        const label = client.name || this.$t('troubleshooting.unpair_single_unknown')
        result.push(row({ id: `client-${client.uuid}`, kind: 'paired', key: key ?? (client.name || client.uuid), own: !!key, label },
          key ? entries[key] : fallback))
      }
      for (const key of Object.keys(entries).sort((a, b) => a.localeCompare(b))) {
        if (!used.has(key)) {
          result.push(row({ id: `entry-${key}`, kind: 'unpaired', key, own: true, label: key }, entries[key]))
        }
      }
      return result
    },
  },
  mounted() {
    this.load()
  },
  beforeUnmount() {
    clearTimeout(this.savedTimer)
  },
  methods: {
    /**
     * @brief Element id of a switch.
     *
     * @param {number} index Row index.
     * @param {string} permission Permission name or `all`.
     * @return {string} Id.
     */
    inputId(index, permission) {
      return `gamelink-permission-${index}-${permission}`
    },
    /**
     * @brief Human-readable label of a permission; unknown ones show their name.
     *
     * @param {string} permission Permission name.
     * @return {string} Label.
     */
    labelOf(permission) {
      const key = `gamelink_permissions.${permission}`
      const label = this.$t(key)
      return label === key ? permission : label
    },
    /**
     * @brief One line of help for a permission; empty for unknown ones.
     *
     * @param {string} permission Permission name.
     * @return {string} Help text.
     */
    helpOf(permission) {
      const key = `gamelink_permissions.${permission}_desc`
      const help = this.$t(key)
      return help === key ? '' : help
    },
    /**
     * @brief Load the permissions file from the host.
     */
    async load() {
      try {
        const response = await fetch('./api/gamelink/permissions')
        const body = await response.json()
        if (body.status !== true) {
          throw new Error(body.error || response.statusText)
        }
        this.file = body
        this.error = ''
      } catch (e) {
        this.error = this.$t('gamelink_permissions.load_error', { error: e.message })
      }
    },
    /**
     * @brief Send one change to the host and show the file it answers with.
     *
     * @param {object} row Row that changed.
     * @param {object} change Body fields besides `client`.
     * @return {Promise<boolean>} Whether the host saved it.
     */
    async send(row, change) {
      this.busy = true
      try {
        const body = row.key === null ? change : { client: row.key, ...change }
        const response = await apiFetch('./api/gamelink/permissions', {
          method: 'POST',
          headers: { 'Content-Type': 'application/json' },
          body: JSON.stringify(body),
        })
        const answer = await response.json()
        if (answer.status !== true) {
          throw new Error(answer.error || response.statusText)
        }
        this.file = answer
        this.error = ''
        this.savedId = row.kind === 'unpaired' && change.remove ? '' : row.id
        clearTimeout(this.savedTimer)
        this.savedTimer = setTimeout(() => { this.savedId = '' }, 2000)
        return true
      } catch (e) {
        this.error = this.$t('gamelink_permissions.save_error', { error: e.message })
        return false
      } finally {
        this.busy = false
      }
    },
    /**
     * @brief Turn a permission of a row on or off. "Everything" off allows nothing. A refused change flips the switch
     * back.
     *
     * @param {object} row Row.
     * @param {string} permission Permission name or `all`.
     * @param {HTMLInputElement} input Switch the user changed.
     * @return {Promise<void>} Settles when the host answered.
     */
    async toggle(row, permission, input) {
      const on = input.checked
      let permissions
      if (permission === 'all') {
        permissions = on ? ['all'] : []
      } else {
        const names = new Set(row.permissions.filter(name => name !== 'all'))
        if (on) {
          names.add(permission)
        } else {
          names.delete(permission)
        }
        const order = this.file.available
        permissions = [...names].sort((a, b) => order.indexOf(a) - order.indexOf(b))
      }
      if (!await this.send(row, { permissions })) {
        input.checked = !on
      }
    },
    /**
     * @brief Remove a row's own entry: a paired client goes back to the default, an unpaired one is forgotten.
     *
     * @param {object} row Row.
     * @return {Promise<void>} Settles when the host answered.
     */
    remove(row) {
      return this.send(row, { remove: true })
    },
  },
}
</script>
