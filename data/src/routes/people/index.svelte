<script lang="ts">
	import { onMount, onDestroy } from 'svelte';
	import { notifications } from '$lib/stores/notifications.svelte.js';

	type C = { type: string; id: string; label: string; canUnlock: boolean };
	type P = { pid: number; name: string; enabled: boolean; credentials: C[] };
	type S = {
		canModify: boolean;
		fingerprintAvailable: boolean;
		fingerprintForeign: boolean;
		fingerprint: { state: string; message: string; slot: number };
		learn: { mode: string; secondsLeft: number; result: string };
		people: P[];
	};

	let d = $state<S | null>(null);
	let name = $state('');
	let t: ReturnType<typeof setInterval>;
	const T: Record<string, string> = { finger: 'Finger', tag: 'NFC', homekey: 'Home Key' };

	async function load() {
		try {
			const j = await (await fetch('/people_data')).json();
			if (j.success) d = j;
		} catch {}
	}
	async function act(b: Record<string, unknown>) {
		try {
			const r = await fetch('/people_data', { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify(b) });
			const j = await r.json();
			if (!r.ok || j.success === false) return notifications.addError(j.error ?? 'Fehler');
			d = j;
		} catch (e) {
			notifications.addError(String(e));
		}
	}
	function ask(q: string, v = '') {
		const s = prompt(q, v)?.trim();
		return s || null;
	}
	function ren(p: P) {
		const n = ask('Name', p.name);
		if (n) act({ action: 'rename_person', pid: p.pid, name: n });
	}
	function del(p: P) {
		if (confirm(`"${p.name}" löschen? Finger werden im Sensor gelöscht.`)) act({ action: 'delete_person', pid: p.pid });
	}
	function learn(p: P, a: string, def: string) {
		const l = ask('Name', def);
		if (l) act({ action: a, pid: p.pid, label: l });
	}
	function rc(c: C) {
		const l = ask('Name', c.label);
		if (l) act({ action: 'rename_credential', type: c.type, id: c.id, label: l });
	}
	function mv(c: C) {
		const n = ask('Person: ' + d!.people.map((p) => p.name).join(', '))?.toLowerCase();
		if (!n) return;
		const p = d!.people.find((p) => p.name.toLowerCase() === n);
		if (!p) notifications.addError('Person nicht gefunden');
		else act({ action: 'move_credential', type: c.type, id: c.id, pid: p.pid });
	}
	function rm(c: C) {
		if (confirm(`"${c.label}" löschen?`)) act({ action: 'delete_credential', type: c.type, id: c.id });
	}

	const busy = $derived(!!d && ['wait1', 'lift', 'wait2', 'saving'].includes(d.fingerprint.state));
	onMount(() => {
		load();
		t = setInterval(load, 1000);
	});
	onDestroy(() => clearInterval(t));
</script>

<div class="max-w-3xl mx-auto p-4 space-y-3">
	<h1 class="text-2xl font-bold">Personen</h1>
	{#if !d}
		<p>…</p>
	{:else}
		{#if !d.canModify}
			<div class="alert alert-warning">Gesperrt: Erst unter System > Security die Web-Anmeldung mit eigenem Passwort aktivieren.</div>
		{/if}
		{#if d.canModify && d.fingerprintForeign}
			<div class="alert alert-error justify-between">
				<span>Fremder oder neuer Fingersensor: Finger sind gesperrt.</span>
				<button class="btn btn-sm" onclick={() => confirm('Sensor selbst getauscht? Alle Finger-Zuordnungen werden gelöscht.') && act({ action: 'pair_sensor' })}>Koppeln</button>
			</div>
		{/if}
		{#if busy}
			<div class="alert alert-info">{d.fingerprint.message}</div>
		{:else if d.fingerprint.state === 'failed'}
			<div class="alert alert-error">{d.fingerprint.message}</div>
		{/if}
		{#if d.learn.mode !== 'none'}
			<div class="alert alert-info justify-between">
				<span>Tag / iPhone jetzt an den Leser halten ({d.learn.secondsLeft} s)</span>
				<button class="btn btn-sm" onclick={() => act({ action: 'cancel_learn' })}>Abbrechen</button>
			</div>
		{:else if d.learn.result}
			<div class="alert">{d.learn.result}</div>
		{/if}
		{#if d.canModify}
			<form class="flex gap-2" onsubmit={(e) => { e.preventDefault(); if (name.trim()) act({ action: 'add_person', name }); name = ''; }}>
				<input class="input input-bordered flex-1" placeholder="Neue Person" bind:value={name} maxlength="31" />
				<button class="btn btn-primary">+</button>
			</form>
		{/if}
		{#each d.people as p (p.pid)}
			<div class="card bg-base-200 card-body p-4">
				<div class="flex justify-between gap-2">
					<b class="text-lg">{p.name}{p.enabled ? '' : ' (gesperrt)'}</b>
					{#if d.canModify}
						<span class="flex gap-1">
							<button class="btn btn-xs" onclick={() => ren(p)}>Name</button>
							<button class="btn btn-xs" onclick={() => act({ action: 'set_enabled', pid: p.pid, enabled: !p.enabled })}>{p.enabled ? 'Sperren' : 'Freigeben'}</button>
							<button class="btn btn-xs btn-error" onclick={() => del(p)}>Löschen</button>
						</span>
					{/if}
				</div>
				{#each p.credentials as c (c.type + c.id)}
					<div class="flex justify-between gap-2 py-1">
						<span>{T[c.type]}: <b>{c.label}</b> <small class="opacity-60">{c.id}</small>{c.canUnlock ? '' : ' (öffnet nicht)'}</span>
						{#if d.canModify}
							<span class="flex gap-1">
								{#if c.type === 'tag'}<button class="btn btn-xs" onclick={() => act({ action: 'set_can_unlock', type: c.type, id: c.id, canUnlock: !c.canUnlock })}>{c.canUnlock ? 'Sperren' : 'Erlauben'}</button>{/if}
								<button class="btn btn-xs" onclick={() => mv(c)}>Zuordnen</button>
								<button class="btn btn-xs" onclick={() => rc(c)}>Name</button>
								<button class="btn btn-xs btn-error" onclick={() => rm(c)}>X</button>
							</span>
						{/if}
					</div>
				{/each}
				{#if d.canModify}
					<div class="flex flex-wrap gap-2">
						<button class="btn btn-sm btn-primary" disabled={!d.fingerprintAvailable || busy} onclick={() => learn(p, 'learn_finger', 'Zeigefinger rechts')}>Finger</button>
						<button class="btn btn-sm" onclick={() => learn(p, 'learn_tag', 'Tag')}>NFC-Tag</button>
						<button class="btn btn-sm" onclick={() => learn(p, 'learn_homekey', 'iPhone')}>Home Key</button>
					</div>
				{/if}
			</div>
		{/each}
	{/if}
</div>
