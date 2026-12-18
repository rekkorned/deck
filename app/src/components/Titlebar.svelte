<script lang="ts">
  import { getCurrentWindow } from "@tauri-apps/api/window";
  import Icon from "./Icon.svelte";
  const win = getCurrentWindow();
</script>

<div class="bar" data-tauri-drag-region>
  <div class="spacer" data-tauri-drag-region></div>
  <button class="ctl" title="Minimize" onclick={() => win.minimize()}><Icon name="minus" size={14} /></button>
  <button class="ctl close" title="Close (Deck keeps running in the tray)" onclick={() => win.hide()}
    ><Icon name="x" size={14} /></button
  >
</div>

<style>
  .bar {
    position: fixed;
    top: 0;
    left: 0;
    right: 0;
    height: 40px;
    display: flex;
    align-items: center;
    z-index: 50;
  }
  .spacer {
    flex: 1;
    height: 100%;
  }
  .ctl {
    width: 46px;
    height: 40px;
    display: grid;
    place-items: center;
    color: var(--text-2);
    transition: background 0.15s;
  }
  .ctl:hover {
    background: rgba(255, 255, 255, 0.08);
    color: var(--text);
  }
  .close:hover {
    background: #c42b1c;
    color: #fff;
  }
</style>
