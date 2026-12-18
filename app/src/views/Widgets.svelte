<script lang="ts">
  import { api, type WidgetInfo } from "../lib/api";
  import { store } from "../lib/store.svelte";
  import spec from "../lib/widget-spec.md?raw";
  import AppIcon from "../components/AppIcon.svelte";
  import Icon from "../components/Icon.svelte";
  import Spinner from "../components/Spinner.svelte";

  const examples = Object.values(
    import.meta.glob("../lib/examples/*.json", { eager: true, import: "default" }),
  ) as Record<string, any>[];

  let message = $state<{ text: string; error?: boolean } | null>(null);
  let busy = $state(false);
  let fileInput: HTMLInputElement | undefined = $state();
  let openSettings = $state<string | null>(null);
  let confirmRemove = $state<string | null>(null);
  let values = $state<Record<string, string>>({});

  let aiOpen = $state(false);
  let idea = $state("");
  let answer = $state("");
  let copied = $state(false);

  let installed = $derived(store.widgets);
  let available = $derived(examples.filter((e) => !installed.some((w) => w.id === e.id)));

  function flash(text: string, error = false) {
    message = { text, error };
    setTimeout(() => (message = null), 5000);
  }

  async function importText(text: string) {
    busy = true;
    try {
      const id = await api.widgetImport(text);
      flash(`“${id}” added. It's on your Deck now.`);
      await store.refreshWidgets();
      const w = store.widgets.find((x) => x.id === id);
      if (w && w.settings.some((s) => s.default === undefined)) openConfig(w);
    } catch (e) {
      flash(String(e), true);
    }
    busy = false;
  }

  async function onFile(e: Event) {
    const f = (e.target as HTMLInputElement).files?.[0];
    if (f) await importText(await f.text());
    if (fileInput) fileInput.value = "";
  }

  function openConfig(w: WidgetInfo) {
    openSettings = openSettings === w.id ? null : w.id;
    values = {};
    for (const s of w.settings) values[s.key] = String(w.config[s.key] ?? s.default ?? "");
  }

  async function saveConfig(w: WidgetInfo) {
    await api.widgetSetConfig(w.id, $state.snapshot(values));
    openSettings = null;
    flash("Saved. Deck picks up the change in a moment.");
  }

  async function exportWidget(w: WidgetInfo) {
    try {
      const path = await api.widgetExport(w.id);
      flash(`Saved to ${path} — share it with anyone who has a Deck. Your settings aren't included.`);
    } catch (e) {
      flash(String(e), true);
    }
  }

  async function remove(w: WidgetInfo) {
    await api.widgetRemove(w.id);
    confirmRemove = null;
    await store.refreshWidgets();
  }

  let prompt = $derived(
    `You are creating a widget for "Deck", a tiny 320x170 desk display. Follow this specification exactly:\n\n${spec}\n\n---\nCreate a Deck widget for this request:\n${idea.trim() || "(describe the widget)"}\n\nReply with ONLY the complete .deckwidget JSON (the Lua code goes in the "script" string, properly escaped). Use "settings" for anything personal like API keys, accounts or locations.`,
  );

  async function copyPrompt() {
    await navigator.clipboard.writeText(prompt);
    copied = true;
    setTimeout(() => (copied = false), 2500);
  }

  async function addFromAnswer() {
    let t = answer.trim();
    const fence = t.match(/```(?:json)?\s*([\s\S]*?)```/);
    if (fence) t = fence[1];
    const a = t.indexOf("{"),
      b = t.lastIndexOf("}");
    if (a < 0 || b < a) return flash("I couldn't find the widget JSON in the answer.", true);
    await importText(t.slice(a, b + 1));
    if (!message?.error) {
      answer = "";
      idea = "";
      aiOpen = false;
    }
  }
</script>

<header class="enter head">
  <div>
    <h2>Widgets</h2>
    <p class="muted">Little apps that run on Deck itself — even when this computer is off.</p>
  </div>
  <div class="acts">
    <button class="btn" onclick={() => fileInput?.click()} disabled={busy}><Icon name="w-download" size={15} /> Import</button>
    <button class="btn primary" onclick={() => (aiOpen = !aiOpen)}><Icon name="w-star" size={15} /> Create with AI</button>
  </div>
  <input bind:this={fileInput} type="file" accept=".deckwidget,.json" hidden onchange={onFile} />
</header>

{#if message}
  <div class="msg enter" class:error={message.error}>
    <Icon name={message.error ? "warning" : "check-circle"} size={16} />
    <span>{message.text}</span>
  </div>
{/if}

{#if aiOpen}
  <div class="card ai enter">
    <div class="step"><span class="n">1</span> Describe your widget</div>
    <textarea
      class="field area"
      rows="2"
      placeholder="e.g. Show the next 3 trams from my stop in Ostrava, or my GitHub notifications count"
      bind:value={idea}
    ></textarea>
    <div class="step">
      <span class="n">2</span> Copy the prompt into Claude, ChatGPT or Codex
      <button class="btn small" onclick={copyPrompt}>{copied ? "Copied ✓" : "Copy prompt"}</button>
    </div>
    <div class="step"><span class="n">3</span> Paste the answer here</div>
    <textarea class="field area mono" rows="4" placeholder="Paste the AI's answer…" bind:value={answer}></textarea>
    <div class="row-end">
      <button class="btn ghost" onclick={() => (aiOpen = false)}>Cancel</button>
      <button class="btn primary" onclick={addFromAnswer} disabled={!answer.trim() || busy}>
        {#if busy}<Spinner size={14} />{/if} Add to Deck
      </button>
    </div>
  </div>
{/if}

{#if installed.length}
  <div class="label sp enter-2">On your Deck</div>
  <div class="group enter-2">
    {#each installed as w (w.id)}
      <div class="item">
        <div class="row">
          <AppIcon id={"w:" + w.id} size={40} />
          <div class="grow">
            <div class="title">{w.name} <span class="ver">{w.version}</span></div>
            {#if w.error}
              <div class="sub err">{w.error}</div>
            {:else}
              <div class="sub">{w.description || (w.onDevice ? "Running on Deck" : "Waiting for Deck…")}</div>
            {/if}
          </div>
          {#if confirmRemove === w.id}
            <button class="btn ghost" onclick={() => (confirmRemove = null)}>Keep</button>
            <button class="btn danger" onclick={() => remove(w)}>Remove</button>
          {:else}
            {#if w.settings.length}
              <button class="iconbtn" title="Settings" onclick={() => openConfig(w)}><Icon name="gear" size={17} /></button>
            {/if}
            <button class="iconbtn" title="Export to share" onclick={() => exportWidget(w)}><Icon name="w-upload" size={17} /></button>
            <button class="iconbtn" title="Remove" onclick={() => (confirmRemove = w.id)}><Icon name="x" size={16} /></button>
          {/if}
        </div>
        {#if openSettings === w.id}
          <form
            class="settings"
            onsubmit={(e) => {
              e.preventDefault();
              saveConfig(w);
            }}
          >
            {#each w.settings as s}
              <label>
                <span>{s.label}</span>
                {#if s.type === "select"}
                  <select class="field" bind:value={values[s.key]}>
                    {#each s.options ?? [] as o}<option value={o}>{o}</option>{/each}
                  </select>
                {:else}
                  <input
                    class="field"
                    type={s.type === "secret" ? "password" : s.type === "number" ? "number" : "text"}
                    bind:value={values[s.key]}
                    autocomplete="off"
                  />
                {/if}
              </label>
            {/each}
            <div class="row-end"><button class="btn primary" type="submit">Save</button></div>
          </form>
        {/if}
      </div>
    {/each}
  </div>
{/if}

{#if available.length}
  <div class="label sp enter-3">Examples</div>
  <div class="group enter-3">
    {#each available as e}
      <div class="row">
        <div class="ex" style="background:{e.color}"><Icon name={"w-" + e.icon} size={22} color="#fff" /></div>
        <div class="grow"><div class="title">{e.name}</div><div class="sub">{e.description}</div></div>
        <button class="btn" onclick={() => importText(JSON.stringify(e))} disabled={busy}>Add</button>
      </div>
    {/each}
  </div>
{/if}

<p class="foot faint enter-4">
  Widgets are single <b>.deckwidget</b> files. Export one to share it — whoever imports it gets the same widget, without
  your passwords or settings.
</p>

<style>
  .head {
    display: flex;
    align-items: flex-end;
    justify-content: space-between;
    gap: 16px;
    margin-bottom: 20px;
  }
  .head p {
    margin-top: 4px;
  }
  .acts {
    display: flex;
    gap: 8px;
    flex: none;
  }
  .msg {
    display: flex;
    gap: 10px;
    align-items: center;
    padding: 10px 14px;
    border-radius: 12px;
    background: rgba(48, 209, 88, 0.12);
    color: var(--text);
    margin-bottom: 14px;
    font-size: 13px;
  }
  .msg :global(svg) {
    color: var(--green);
  }
  .msg.error {
    background: rgba(255, 69, 58, 0.12);
  }
  .msg.error :global(svg) {
    color: var(--red);
  }
  .ai {
    padding: 16px;
    display: flex;
    flex-direction: column;
    gap: 10px;
    margin-bottom: 8px;
  }
  .step {
    display: flex;
    align-items: center;
    gap: 10px;
    font-weight: 600;
    font-size: 13px;
  }
  .n {
    width: 20px;
    height: 20px;
    border-radius: 50%;
    background: var(--accent);
    color: #1a1000;
    display: grid;
    place-items: center;
    font-size: 11px;
    font-weight: 700;
  }
  .area {
    height: auto;
    padding: 10px 12px;
    resize: vertical;
    font: inherit;
    user-select: text;
  }
  .mono {
    font: 12px/1.4 ui-monospace, "Cascadia Mono", Consolas, monospace;
  }
  .small {
    height: 28px;
    padding: 0 12px;
    font-size: 12px;
    margin-left: auto;
  }
  .row-end {
    display: flex;
    justify-content: flex-end;
    gap: 8px;
  }
  .label.sp {
    margin-top: 22px;
  }
  .item + .item {
    border-top: 1px solid var(--line);
  }
  .ver {
    font-size: 11.5px;
    color: var(--text-3);
    font-weight: 500;
    margin-left: 4px;
  }
  .err {
    color: var(--red) !important;
  }
  .iconbtn {
    width: 34px;
    height: 34px;
    border-radius: 9px;
    display: grid;
    place-items: center;
    color: var(--text-2);
  }
  .iconbtn:hover {
    background: var(--card-hover);
    color: var(--text);
  }
  .settings {
    padding: 4px 16px 16px 70px;
    display: grid;
    gap: 10px;
    animation: fade-up 0.3s var(--ease) both;
  }
  .settings label {
    display: grid;
    gap: 4px;
    font-size: 12.5px;
    color: var(--text-2);
  }
  select.field {
    appearance: auto;
  }
  .ex {
    width: 40px;
    height: 40px;
    border-radius: 10px;
    display: grid;
    place-items: center;
    flex: none;
  }
  .foot {
    font-size: 12.5px;
    margin: 14px 4px 0;
  }
</style>
