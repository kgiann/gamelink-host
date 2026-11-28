<template>
  <div class="card" id="host-status">
    <div class="card-body">
      <div class="d-flex align-items-start justify-content-between gap-3 flex-wrap">
        <div>
          <h2 class="h4 mb-1">{{ hostName }}</h2>
          <div class="text-muted" v-if="version.commit">
            {{ $t('gamelink.build') }} <code class="gamelink-commit">{{ version.commit }}</code>
            <span v-if="version.dirty" class="badge text-bg-warning ms-1">{{ $t('gamelink.build_dirty') }}</span>
            <span v-if="version.base" class="ms-1">{{ $t('gamelink.build_base', { version: version.base }) }}</span>
          </div>
          <div class="text-muted" v-else-if="version.raw">
            {{ $t('gamelink.version') }} <code class="gamelink-commit">{{ version.raw }}</code>
          </div>
        </div>
        <RouterLink class="btn btn-primary" to="/config#gamelink">
          <settings :size="18" class="icon"></settings>
          {{ $t('gamelink.settings') }}
        </RouterLink>
      </div>
      <div class="d-flex flex-wrap gap-2 mt-3" v-if="config">
        <span v-for="feature in features" :key="feature.id" class="gamelink-chip" :class="{ 'is-off': !feature.on }"
              :title="feature.on ? $t('gamelink.feature_on') : $t('gamelink.feature_off')">
          <check v-if="feature.on" :size="14"></check>
          {{ $t(feature.labelKey, feature.params || {}) }}
        </span>
      </div>
    </div>
  </div>
</template>

<script>
import { Check, Settings } from '@lucide/vue'
import { gamelinkFeatures } from './gamelink_features'
import { parseGameLinkVersion } from './gamelink_version'

/**
 * @brief Home-tab card with the host's name, the running GameLink build and which GameLink features are on.
 */
export default {
  name: 'HostStatusCard',
  components: { Check, Settings },
  props: {
    /** Values from `/api/config`, or null while loading. */
    config: {
      type: Object,
      default: null,
    },
  },
  computed: {
    hostName() {
      return this.config?.sunshine_name || this.$t('gamelink.host')
    },
    version() {
      return parseGameLinkVersion(this.config?.version)
    },
    features() {
      return gamelinkFeatures(this.config)
    },
  },
}
</script>
