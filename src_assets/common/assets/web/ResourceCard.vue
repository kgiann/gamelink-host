<template>
    <!-- GameLink: upstream's website, documentation, Discord and discussion links are not shown. -->
    <div class="card">
        <div class="card-body">
            <h2>{{ $t('resource_card.legal') }}</h2>
            <p class="mb-0">{{ $t('resource_card.legal_desc') }}</p>
        </div>
    </div>
</template>

<script>
/**
 * @brief Licence note for the GameLink host, shown on the welcome page.
 */
export default {
  name: 'ResourceCard',
}
</script>
