<template>
  <nav class="navbar navbar-sunshine">
    <div class="container-fluid">
      <span class="navbar-brand" title="GameLink">
        <GameLinkBrand/>
      </span>
      <ThemeToggle/>
    </div>
  </nav>
</template>

<script>
import GameLinkBrand from './GameLinkBrand.vue'
import ThemeToggle from './ThemeToggle.vue'

export default {
  components: {
    GameLinkBrand,
    ThemeToggle,
  },
}
</script>
