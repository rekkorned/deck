<script lang="ts">
  let { checked = $bindable(false), onchange }: { checked?: boolean; onchange?: (v: boolean) => void } = $props();
  function flip() {
    checked = !checked;
    onchange?.(checked);
  }
</script>

<button class="toggle" class:on={checked} role="switch" aria-label="Toggle" aria-checked={checked} onclick={flip}>
  <span class="knob"></span>
</button>

<style>
  .toggle {
    position: relative;
    width: 44px;
    height: 26px;
    border-radius: 13px;
    background: rgba(120, 120, 128, 0.32);
    transition: background 0.25s var(--ease);
    flex: none;
  }
  .toggle.on {
    background: var(--green);
  }
  .knob {
    position: absolute;
    top: 2px;
    left: 2px;
    width: 22px;
    height: 22px;
    border-radius: 50%;
    background: #fff;
    box-shadow: 0 2px 6px rgba(0, 0, 0, 0.3);
    transition: transform 0.32s var(--spring);
  }
  .on .knob {
    transform: translateX(18px);
  }
  .toggle:active .knob {
    width: 26px;
  }
  .on:active .knob {
    transform: translateX(14px);
  }
</style>
