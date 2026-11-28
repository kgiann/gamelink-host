<template>
  <span class="gamelink-brand">
    <img :src="iconUrl" width="36" height="36" alt="">
    <span>GameLink</span>
  </span>
</template>

<script>
// Imported so Vite bundles it under /assets/, the only folder the host serves files from.
import iconUrl from './images/gamelink-icon-96.png'

/**
 * @brief GameLink app icon and wordmark used as the navbar brand.
 */
export default {
  name: 'GameLinkBrand',
  data() {
    return { iconUrl }
  },
}
</script>
