<script setup>
import Checkbox from '../../Checkbox.vue'
import { computed, ref } from 'vue'
import { gamelinkDefaultsFor, gamelinkPadsOn } from '../../gamelink_features'

const props = defineProps({
  platform: String,
  config: Object
})
const config = ref(props.config)

/**
 * @brief "Use GameLink pads" as a checkbox over `gamepad_driver`.
 *
 * Unset means GameLink pads on Windows. On selects the GameLink pad driver; off goes back to upstream's "All Available
 * Drivers", and any other backend can still be picked under Input.
 */
const gamelinkPads = computed({
  get: () => gamelinkPadsOn(config.value, props.platform) ? 'enabled' : 'disabled',
  set: value => { config.value.gamepad_driver = value === 'enabled' ? 'gamelink' : 'all' },
})

/** @brief GameLink tab defaults for the host's platform. */
const gamelinkDefaults = computed(() => gamelinkDefaultsFor(props.platform))

/**
 * @brief Whether a GameLink tab default is on, for the "Default: ..." hint under each checkbox.
 *
 * @param {string} key Option name.
 * @return {string} "true" or "false".
 */
function defaultOf(key) {
  return gamelinkDefaults.value[key] === 'enabled' ? 'true' : 'false'
}
</script>

<template>
  <div id="gamelink" class="config-page">
    <p class="text-muted">{{ $t('config.gamelink_intro') }}</p>

    <h3 class="h5 mt-4 mb-3">{{ $t('config.gamelink_section_shell') }}</h3>
    <p class="form-text mt-n2">{{ $t('config.gamelink_section_shell_desc') }}</p>
    <Checkbox class="mb-3" id="gamelink_hide_cursor" locale-prefix="config"
              v-model="config.gamelink_hide_cursor" :default="defaultOf('gamelink_hide_cursor')"></Checkbox>
    <Checkbox class="mb-3" id="gamelink_hide_taskbar" locale-prefix="config"
              v-model="config.gamelink_hide_taskbar" :default="defaultOf('gamelink_hide_taskbar')"></Checkbox>
    <Checkbox class="mb-3" id="gamelink_focus_steam" locale-prefix="config"
              v-model="config.gamelink_focus_steam" :default="defaultOf('gamelink_focus_steam')"></Checkbox>
    <Checkbox class="mb-3" id="gamelink_keep_focus" locale-prefix="config"
              v-model="config.gamelink_keep_focus" :default="defaultOf('gamelink_keep_focus')"></Checkbox>

    <h3 class="h5 mt-4 mb-3">{{ $t('config.gamelink_section_sleep') }}</h3>
    <Checkbox class="mb-3" id="gamelink_sleep_on_disconnect" locale-prefix="config"
              v-model="config.gamelink_sleep_on_disconnect" :default="defaultOf('gamelink_sleep_on_disconnect')"></Checkbox>
    <div class="mb-3">
      <label for="gamelink_sleep_delay" class="form-label">{{ $t('config.gamelink_sleep_delay') }}</label>
      <input type="number" min="0" max="3600" class="form-control" id="gamelink_sleep_delay"
             :placeholder="String(gamelinkDefaults.gamelink_sleep_delay)" v-model="config.gamelink_sleep_delay" />
      <div class="form-text">{{ $t('config.gamelink_sleep_delay_desc') }}</div>
    </div>

    <h3 class="h5 mt-4 mb-3">{{ $t('config.gamelink_section_pad') }}</h3>
    <Checkbox class="mb-3" id="gamelink_pads" locale-prefix="config" v-model="gamelinkPads">
      <a href="/config#gamepad">{{ $t('config.gamelink_pads_type_link') }}</a>
    </Checkbox>
    <Checkbox class="mb-3" id="gamelink_pad_swap_face_buttons" locale-prefix="config"
              v-model="config.gamelink_pad_swap_face_buttons" :default="defaultOf('gamelink_pad_swap_face_buttons')"></Checkbox>

    <h3 class="h5 mt-4 mb-3">{{ $t('config.gamelink_section_display') }}</h3>
    <Checkbox class="mb-3" id="gamelink_virtual_display" locale-prefix="config"
              v-model="config.gamelink_virtual_display" :default="defaultOf('gamelink_virtual_display')">
      <a href="/config#dd_configuration_option">{{ $t('config.gamelink_virtual_display_link') }}</a>
    </Checkbox>

    <h3 class="h5 mt-4 mb-3">{{ $t('config.gamelink_section_actions') }}</h3>
    <Checkbox class="mb-3" id="gamelink_actions" locale-prefix="config"
              v-model="config.gamelink_actions" :default="defaultOf('gamelink_actions')"></Checkbox>
    <div class="mb-3">
      <label for="gamelink_quit_timeout" class="form-label">{{ $t('config.gamelink_quit_timeout') }}</label>
      <input type="number" min="1" max="300" class="form-control" id="gamelink_quit_timeout"
             :placeholder="String(gamelinkDefaults.gamelink_quit_timeout)" v-model="config.gamelink_quit_timeout" />
      <div class="form-text">{{ $t('config.gamelink_quit_timeout_desc') }}</div>
    </div>
  </div>
</template>
