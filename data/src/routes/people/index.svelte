<script lang="ts">
	import { onMount, onDestroy } from 'svelte';
	import { notifications } from '$lib/stores/notifications.svelte.js';

	type Cred = { type: 'finger' | 'tag' | 'homekey'; id: string; label: string; canUnlock: boolean };
	type Person = { pid: number; name: string; enabled: boolean; credentials: Cred[] };
	type State = {
		canModify: boolean;
		fingerprintAvailable: boolean;
		fingerprint: { state: string; message: string; slot: number };
		learn: { mode: string; pid: number; secondsLeft: number; result: string };
		people: Person[];
	};

	let data = $state<State | null>(null);
	let newName = $state('');
	let timer: ReturnType<typeof setInterval>;

	const typeLabel = { finger: 'Finger', tag: 'NFC-Tag', homekey: 'Home Key' } as const;

	async function load() {
		try {
			const res = await fetch('/people');
			const j = await res.json();
			if (j.success) data = j as State;
		} catch {
			/* device busy, try again on next tick */
		}
	}

	async function act(body: Record<string, unknown>) {
		try {
			const res = await fetch('/people', {
				method: 'POST',
				headers: { 'Content-Type': 'application/json' },
				body: JSON.stringify(body)
			});
			const j = await res.json();
			if (!res.ok || j.success === false) {
				notifications.addError(j.error ?? 'Fehlgeschlagen');
				return;
			}
			data = j as State;
		} catch (e) {
			notifications.addError(e instanceof Error ? e.message : 'Fehler');
		}
	}

	function ask(text: string, def = ''): string | null {
		const v = prompt(text, def);
		return v === null || v.trim() === '' ? null : v.trim();
	}

	function addPerson() {
		if (!newName.trim()) return;
		act({ action: 'add_person', name: newName.trim() });
		newName = '';
	}
	function rename(p: Person) {
		const n = ask('Neuer Name', p.name);
		if (n) act({ action: 'rename_person', pid: p.pid, name: n });
	}
	function removePerson(p: Person) {
		const fingers = p.credentials.filter((c) => c.type === 'finger').length;
		const extra = fingers ? ` Seine ${fingers} Finger werden auch aus dem Sensor geloescht.` : '';
		if (confirm(`"${p.name}" wirklich loeschen?${extra}`)) act({ action: 'delete_person', pid: p.pid });
	}
	function learnFinger(p: Person) {
		const l = ask('Name des Fingers', 'rechter Zeigefinger');
		if (l) act({ action: 'learn_finger', pid: p.pid, label: l });
	}
	function learnTag(p: Person) {
		const l = ask('Name des Tags', 'Schluesselanhaenger');
		if (l) act({ action: 'learn_tag', pid: p.pid, label: l });
	}
	function learnHomeKey(p: Person) {
		const l = ask('Name des Geraets', 'iPhone');
		if (l) act({ action: 'learn_homekey', pid: p.pid, label: l });
	}
	function renameCred(c: Cred) {
		const l = ask('Neuer Name', c.label);
		if (l) act({ action: 'rename_credential', type: c.type, id: c.id, label: l });
	}
	function removeCred(c: Cred) {
		if (confirm(`"${c.label}" wirklich loeschen?`)) act({ action: 'delete_credential', type: c.type, id: c.id });
	}

	const enrolling = $derived(
		data !== null && ['wait1', 'lift', 'wait2', 'saving'].includes(data.fingerprint.state)
	);

	onMount(() => {
		load();
		timer = setInterval(load, 1000);
	});
	onDestroy(() => clearInterval(timer));
</script>

<div class="max-w-3xl mx-auto p-4 space-y-4">
	<h1 class="text-2xl font-bold">Personen</h1>

	{#if !data}
		<p>Lade ...</p>
	{:else}
		{#if !data.canModify}
			<div class="alert alert-warning">
				Nur Ansicht. Zum Anlernen und Loeschen muss unter Misc die Web-Anmeldung aktiviert sein, sonst
				koennte jeder im Netz einen Finger als Schluessel hinzufuegen.
			</div>
		{/if}

		{#if enrolling}
			<div class="alert alert-info">
				<span><b>Finger anlernen:</b> {data.fingerprint.message}</span>
			</div>
		{:else if data.fingerprint.state === 'done'}
			<div class="alert alert-success">Finger gespeichert (Platz {data.fingerprint.slot}).</div>
		{:else if data.fingerprint.state === 'failed'}
			<div class="alert alert-error">Anlernen fehlgeschlagen: {data.fingerprint.message}</div>
		{/if}

		{#if data.learn.mode !== 'none'}
			<div class="alert alert-info flex justify-between">
				<span>
					Bitte jetzt {data.learn.mode === 'tag' ? 'den NFC-Tag' : 'das iPhone mit Home Key'} an den Leser
					halten ({data.learn.secondsLeft} s)
				</span>
				<button class="btn btn-sm" onclick={() => act({ action: 'cancel_learn' })}>Abbrechen</button>
			</div>
		{:else if data.learn.result}
			<div class="alert">{data.learn.result}</div>
		{/if}

		{#if data.canModify}
			<form class="flex gap-2" onsubmit={(e) => { e.preventDefault(); addPerson(); }}>
				<input class="input input-bordered flex-1" placeholder="Neue Person, z. B. Stefan" bind:value={newName} maxlength="31" />
				<button class="btn btn-primary" type="submit">Hinzufuegen</button>
			</form>
		{/if}

		{#each data.people as p (p.pid)}
			<div class="card bg-base-200 shadow">
				<div class="card-body p-4">
					<div class="flex items-center justify-between gap-2">
						<h2 class="card-title">
							{p.name}
							{#if !p.enabled}<span class="badge badge-error">gesperrt</span>{/if}
						</h2>
						{#if data.canModify}
							<div class="flex flex-wrap gap-1">
								<button class="btn btn-xs" onclick={() => rename(p)}>Umbenennen</button>
								<button class="btn btn-xs" onclick={() => act({ action: 'set_enabled', pid: p.pid, enabled: !p.enabled })}>
									{p.enabled ? 'Sperren' : 'Freigeben'}
								</button>
								<button class="btn btn-xs btn-error" onclick={() => removePerson(p)}>Loeschen</button>
							</div>
						{/if}
					</div>

					<ul class="divide-y divide-base-300">
						{#each p.credentials as c (c.type + c.id)}
							<li class="py-2 flex items-center justify-between gap-2">
								<div>
									<span class="badge badge-outline mr-2">{typeLabel[c.type]}</span>
									<b>{c.label}</b>
									<span class="text-xs opacity-60 ml-1">{c.type === 'finger' ? `Platz ${c.id}` : c.id}</span>
									{#if c.type === 'tag' && !c.canUnlock}
										<span class="badge badge-ghost ml-1">oeffnet nicht</span>
									{/if}
								</div>
								{#if data.canModify}
									<div class="flex flex-wrap gap-1">
										{#if c.type === 'tag'}
											<button class="btn btn-xs" onclick={() => act({ action: 'set_can_unlock', type: c.type, id: c.id, canUnlock: !c.canUnlock })}>
												{c.canUnlock ? 'Oeffnen verbieten' : 'Oeffnen erlauben'}
											</button>
										{/if}
										<button class="btn btn-xs" onclick={() => renameCred(c)}>Umbenennen</button>
										<button class="btn btn-xs btn-error" onclick={() => removeCred(c)}>Loeschen</button>
									</div>
								{/if}
							</li>
						{:else}
							<li class="py-2 opacity-60">Noch nichts zugeordnet</li>
						{/each}
					</ul>

					{#if data.canModify}
						<div class="flex flex-wrap gap-2 pt-2">
							<button class="btn btn-sm btn-primary" disabled={!data.fingerprintAvailable || enrolling} onclick={() => learnFinger(p)}>Finger anlernen</button>
							<button class="btn btn-sm" onclick={() => learnTag(p)}>NFC-Tag anlernen</button>
							<button class="btn btn-sm" onclick={() => learnHomeKey(p)}>Home Key zuordnen</button>
						</div>
					{/if}
				</div>
			</div>
		{/each}
		{#if data.people.length === 0}
			<p class="opacity-70">Noch keine Personen. Fingerabdruecke, die schon im Sensor sind, erscheinen unter "Nicht zugeordnet".</p>
		{/if}

		{#if data.canModify && data.fingerprintAvailable}
			<div class="pt-4">
				<button class="btn btn-sm btn-outline btn-error" onclick={() => confirm('ALLE Finger aus dem Sensor loeschen?') && act({ action: 'delete_all_fingers' })}>
					Alle Finger loeschen
				</button>
			</div>
		{/if}
	{/if}
</div>
