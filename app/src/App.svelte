<script lang="ts">
  import { onMount } from "svelte";
  import { api } from "./lib/api";
  import { store } from "./lib/store.svelte";
  import Titlebar from "./components/Titlebar.svelte";
  import Onboarding from "./views/Onboarding.svelte";
  import Main from "./views/Main.svelte";

  let ready = $state(false);
  let onboarding = $state(false);
  let reinstall = $state(false);

  onMount(async () => {
    const mica = await api.windowEffects().catch(() => false);
    if (!mica) document.body.classList.add("solid");
    await store.init();
    onboarding = !store.config?.onboarded || !store.config?.device;
    ready = true;
  });
  // no browser context menu: this is an app, not a web page
  document.addEventListener("contextmenu", (e) => e.preventDefault());
</script>

<Titlebar />
<div class="shell">
  {#if ready}
    {#if onboarding}
      <Onboarding forceInstall={reinstall} ondone={() => ((onboarding = false), (reinstall = false))} />
    {:else}
      <Main onreset={(r) => ((reinstall = !!r), (onboarding = true))} />
    {/if}
  {/if}
</div>

<style>
  .shell {
    height: 100%;
    background: rgba(12, 12, 14, 0.38);
  }
  :global(body.solid) .shell {
    background: transparent;
  }
</style>
