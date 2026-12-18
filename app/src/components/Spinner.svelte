<script lang="ts">
  let { size = 16 }: { size?: number } = $props();
</script>

<span class="sp" style="width:{size}px;height:{size}px"></span>

<style>
  .sp {
    display: inline-block;
    border-radius: 50%;
    border: 2px solid rgba(255, 255, 255, 0.15);
    border-top-color: currentColor;
    animation: r 0.7s linear infinite;
    flex: none;
  }
  @keyframes r {
    to {
      transform: rotate(360deg);
    }
  }
</style>
