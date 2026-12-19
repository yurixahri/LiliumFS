<script lang="ts">
    import { onMount, onDestroy } from 'svelte';
    import { PUBLIC_APP_VERSION, PUBLIC_staticURL } from '$env/static/public';
    import { EVENTS, rootUrl } from '$lib/stores/globalValues';
    import { Button } from '$lib/components/ui/button/index.js';
    import { Input } from '$lib/components/ui/input/index.js';
    import { Progress } from '$lib/components/ui/progress/index.js';
    import { Separator } from '$lib/components/ui/separator/index.js';
    import {
        Activity,
        ArrowDownToLine,
        ArrowUpFromLine,
        ExternalLink,
        Package,
        Trash2,
        Wifi,
        WifiOff
    } from 'lucide-svelte';

    interface TransferItem {
        id: number;
        type: 'download' | 'upload' | 'tar' | string;
        name: string;
        ip: string;
        user: string;
        total: number;
        transferred: number;
        speed: number;
    }

    interface ActionLogItem {
        id: number;
        time: string;
        action: string;
        user: string;
        ip: string;
        detail: string;
    }

    let connected = $state(false);
    let transfers: TransferItem[] = $state([]);
    let logs: ActionLogItem[] = $state([]);

    let searchQuery = $state('');
    let actionFilter = $state('ALL');

    const filterOptions = ['ALL', 'DOWNLOAD', 'UPLOAD', 'TAR', 'DELETE', 'MKDIR', 'LOGIN', 'ADMIN'];

    let filteredLogs = $derived.by(() => {
        const q = searchQuery.trim().toLowerCase();
        return logs
            .slice()
            .reverse()
            .filter((item) => {
                if (actionFilter !== 'ALL') {
                    if (actionFilter === 'LOGIN') {
                        if (!['LOGIN', 'LOGIN_FAILED', 'LOGOUT'].includes(item.action)) return false;
                    } else if (actionFilter === 'UPLOAD') {
                        if (!['UPLOAD', 'UPLOAD_ABORTED'].includes(item.action)) return false;
                    } else if (item.action !== actionFilter) {
                        return false;
                    }
                }
                if (!q) return true;
                return (
                    item.action.toLowerCase().includes(q) ||
                    item.user.toLowerCase().includes(q) ||
                    item.ip.toLowerCase().includes(q) ||
                    item.detail.toLowerCase().includes(q)
                );
            });
    });

    let totalDownSpeed = $derived(
        transfers
            .filter((t) => t.type === 'download' || t.type === 'tar')
            .reduce((sum, t) => sum + (t.speed || 0), 0)
    );
    let totalUpSpeed = $derived(
        transfers
            .filter((t) => t.type === 'upload')
            .reduce((sum, t) => sum + (t.speed || 0), 0)
    );

    function formatBytes(bytes: number): string {
        if (!bytes || bytes <= 0) return '0 B';
        if (bytes < 1024) return `${bytes} B`;
        if (bytes < 1024 * 1024) return `${(bytes / 1024).toFixed(1)} KB`;
        if (bytes < 1024 * 1024 * 1024) return `${(bytes / (1024 * 1024)).toFixed(2)} MB`;
        return `${(bytes / (1024 * 1024 * 1024)).toFixed(2)} GB`;
    }

    function formatSpeed(bps: number): string {
        return `${formatBytes(Math.max(0, Math.round(bps)))}/s`;
    }

    function actionBadgeClass(action: string): string {
        switch (action) {
            case 'DOWNLOAD':
            case 'TAR':
                return 'bg-sky-500/15 text-sky-400 border-sky-500/30';
            case 'UPLOAD':
                return 'bg-emerald-500/15 text-emerald-400 border-emerald-500/30';
            case 'UPLOAD_ABORTED':
            case 'LOGIN_FAILED':
            case 'DELETE':
                return 'bg-rose-500/15 text-rose-400 border-rose-500/30';
            case 'LOGIN':
            case 'LOGOUT':
                return 'bg-violet-500/15 text-violet-400 border-violet-500/30';
            case 'MKDIR':
                return 'bg-amber-500/15 text-amber-400 border-amber-500/30';
            default:
                return 'bg-muted text-muted-foreground border-border';
        }
    }

    function getAdminWsUrl(): string {
        if (rootUrl.startsWith('http://') || rootUrl.startsWith('https://')) {
            const parsed = new URL(rootUrl);
            const proto = parsed.protocol === 'https:' ? 'wss:' : 'ws:';
            return `${proto}//${parsed.host}/__/ws?mode=admin`;
        }
        const proto = window.location.protocol === 'https:' ? 'wss:' : 'ws:';
        return `${proto}//${window.location.host}/__/ws?mode=admin`;
    }

    let socket: WebSocket | null = null;
    let reconnectTimer: ReturnType<typeof setTimeout> | null = null;
    let destroyed = false;

    function connectDashboardWs() {
        if (destroyed) return;
        try {
            const ws = new WebSocket(getAdminWsUrl());
            socket = ws;

            ws.onopen = () => {
                connected = true;
            };

            ws.onmessage = (event) => {
                try {
                    const msg = JSON.parse(event.data);
                    switch (msg.event) {
                        case EVENTS.DASHBOARD_INIT:
                            logs = Array.isArray(msg.data?.logs) ? msg.data.logs : [];
                            transfers = Array.isArray(msg.data?.transfers) ? msg.data.transfers : [];
                            break;
                        case EVENTS.ACTION_LOG:
                            if (msg.data) {
                                logs = [...logs.slice(-199), msg.data];
                            }
                            break;
                        case EVENTS.TRANSFERS_UPDATE:
                            transfers = Array.isArray(msg.data) ? msg.data : [];
                            break;
                        case EVENTS.CLEAR_LOGS:
                            logs = [];
                            break;
                    }
                } catch {
                    // ignore malformed payloads
                }
            };

            ws.onerror = () => {
                connected = false;
            };

            ws.onclose = () => {
                connected = false;
                if (!destroyed) {
                    reconnectTimer = setTimeout(connectDashboardWs, 2000);
                }
            };
        } catch {
            connected = false;
            if (!destroyed) {
                reconnectTimer = setTimeout(connectDashboardWs, 2000);
            }
        }
    }

    function clearLogs() {
        if (socket && socket.readyState === WebSocket.OPEN) {
            socket.send(JSON.stringify({ event: EVENTS.CLEAR_LOGS, data: null }));
        } else {
            logs = [];
        }
    }

    onMount(() => {
        connectDashboardWs();
    });

    onDestroy(() => {
        destroyed = true;
        if (reconnectTimer) clearTimeout(reconnectTimer);
        if (socket && (socket.readyState === WebSocket.OPEN || socket.readyState === WebSocket.CONNECTING)) {
            socket.close();
        }
    });
</script>

<div class="flex flex-col gap-6 px-4 pb-8 overflow-y-auto flex-1">
    <!-- Header -->
    <div class="flex flex-wrap items-center justify-between gap-4">
        <div class="flex items-center gap-4">
            <img class="h-12 object-contain" src="{PUBLIC_staticURL}logo.png" alt="Logo" />
            <div class="flex flex-wrap items-center gap-2">
                <a
                    target="_blank"
                    rel="noopener noreferrer"
                    href="https://github.com/yurixahri/LiliumFS"
                    class="text-xs bg-muted px-2.5 py-1 rounded-sm hover:bg-accent transition-colors"
                >
                    v{PUBLIC_APP_VERSION}
                </a>
                <a
                    target="_blank"
                    rel="noopener noreferrer"
                    href="/"
                    class="text-xs bg-muted px-2.5 py-1 rounded-sm hover:bg-accent transition-colors inline-flex items-center gap-1"
                >
                    Main page
                    <ExternalLink class="w-3 h-3" />
                </a>
            </div>
        </div>

        <div
            class="inline-flex items-center gap-2 text-xs px-3 py-1.5 rounded-full border {connected
                ? 'border-emerald-500/30 bg-emerald-500/10 text-emerald-400'
                : 'border-amber-500/30 bg-amber-500/10 text-amber-400'}"
        >
            {#if connected}
                <Wifi class="w-3.5 h-3.5" />
                <span>Live</span>
            {:else}
                <WifiOff class="w-3.5 h-3.5" />
                <span>Reconnecting...</span>
            {/if}
        </div>
    </div>

    <!-- Summary Cards -->
    <div class="grid grid-cols-1 sm:grid-cols-3 gap-3">
        <div class="rounded-md border bg-card/80 p-4 flex flex-col gap-1">
            <span class="text-xs text-muted-foreground">Active Transfers</span>
            <span class="text-2xl font-semibold">{transfers.length}</span>
        </div>
        <div class="rounded-md border bg-card/80 p-4 flex flex-col gap-1">
            <span class="text-xs text-muted-foreground">Live Bandwidth</span>
            <div class="flex items-center gap-4 text-sm font-medium mt-1">
                <span class="inline-flex items-center gap-1 text-sky-400">
                    <ArrowDownToLine class="w-4 h-4" />
                    {formatSpeed(totalDownSpeed)}
                </span>
                <span class="inline-flex items-center gap-1 text-emerald-400">
                    <ArrowUpFromLine class="w-4 h-4" />
                    {formatSpeed(totalUpSpeed)}
                </span>
            </div>
        </div>
        <div class="rounded-md border bg-card/80 p-4 flex flex-col gap-1">
            <span class="text-xs text-muted-foreground">Recent Actions</span>
            <span class="text-2xl font-semibold">{logs.length}</span>
        </div>
    </div>

    <!-- Realtime Transfers Table -->
    <div class="rounded-md border bg-card/80 flex flex-col">
        <div class="flex items-center justify-between px-4 py-3 border-b">
            <div class="flex items-center gap-2">
                <Activity class="w-4 h-4 text-muted-foreground" />
                <h2 class="text-sm font-semibold">Realtime File Transfers</h2>
            </div>
            <span class="text-xs text-muted-foreground">{transfers.length} active</span>
        </div>

        <div class="overflow-x-auto">
            <table class="w-full text-sm">
                <thead class="text-xs text-muted-foreground border-b bg-muted/40">
                    <tr>
                        <th class="text-left font-medium px-4 py-2.5 w-28">Type</th>
                        <th class="text-left font-medium px-4 py-2.5">Name</th>
                        <th class="text-left font-medium px-4 py-2.5 w-40">IP</th>
                        <th class="text-right font-medium px-4 py-2.5 w-32">Speed</th>
                        <th class="text-right font-medium px-4 py-2.5 w-48">Progress</th>
                    </tr>
                </thead>
                <tbody class="divide-y divide-border">
                    {#if transfers.length === 0}
                        <tr>
                            <td colspan="5" class="px-4 py-8 text-center text-muted-foreground text-xs">
                                No active file downloads or uploads
                            </td>
                        </tr>
                    {:else}
                        {#each transfers as item (item.id)}
                            <tr class="hover:bg-accent/40 transition-colors">
                                <td class="px-4 py-2.5">
                                    {#if item.type === 'upload'}
                                        <span class="inline-flex items-center gap-1 text-xs px-2 py-0.5 rounded-sm border bg-emerald-500/15 text-emerald-400 border-emerald-500/30">
                                            <ArrowUpFromLine class="w-3 h-3" />
                                            Upload
                                        </span>
                                    {:else if item.type === 'tar'}
                                        <span class="inline-flex items-center gap-1 text-xs px-2 py-0.5 rounded-sm border bg-amber-500/15 text-amber-400 border-amber-500/30">
                                            <Package class="w-3 h-3" />
                                            Tar
                                        </span>
                                    {:else}
                                        <span class="inline-flex items-center gap-1 text-xs px-2 py-0.5 rounded-sm border bg-sky-500/15 text-sky-400 border-sky-500/30">
                                            <ArrowDownToLine class="w-3 h-3" />
                                            Download
                                        </span>
                                    {/if}
                                </td>
                                <td class="px-4 py-2.5 font-medium break-all">
                                    {item.name}
                                    {#if item.user && item.user !== 'guest'}
                                        <span class="ml-2 text-xs text-muted-foreground">({item.user})</span>
                                    {/if}
                                </td>
                                <td class="px-4 py-2.5 font-mono text-xs text-muted-foreground">{item.ip}</td>
                                <td class="px-4 py-2.5 text-right font-mono text-xs">{formatSpeed(item.speed)}</td>
                                <td class="px-4 py-2.5 text-right">
                                    {#if item.total > 0}
                                        {@const pct = Math.min(100, (item.transferred / item.total) * 100)}
                                        <div class="flex flex-col items-end gap-1">
                                            <span class="text-xs font-mono text-muted-foreground">
                                                {formatBytes(item.transferred)} / {formatBytes(item.total)} ({pct.toFixed(0)}%)
                                            </span>
                                            <Progress value={pct} max={100} class="h-1.5 w-36" />
                                        </div>
                                    {:else}
                                        <span class="text-xs font-mono text-muted-foreground">
                                            {formatBytes(item.transferred)}
                                        </span>
                                    {/if}
                                </td>
                            </tr>
                        {/each}
                    {/if}
                </tbody>
            </table>
        </div>
    </div>

    <Separator />

    <!-- Action Log -->
    <div class="rounded-md border bg-card/80 flex flex-col">
        <div class="flex flex-wrap items-center justify-between gap-3 px-4 py-3 border-b">
            <h2 class="text-sm font-semibold">Action Log</h2>
            <div class="flex flex-wrap items-center gap-2">
                <Input
                    bind:value={searchQuery}
                    placeholder="Filter IP, user, path..."
                    class="h-8 w-48 text-xs"
                />
                <Button variant="secondary" size="sm" onclick={clearLogs} class="h-8 text-xs">
                    <Trash2 class="w-3.5 h-3.5 mr-1" />
                    Clear
                </Button>
            </div>
        </div>

        <div class="flex flex-wrap gap-1.5 px-4 py-2 border-b bg-muted/20">
            {#each filterOptions as opt}
                <button
                    type="button"
                    onclick={() => (actionFilter = opt)}
                    class="text-xs px-2.5 py-1 rounded-sm border transition-colors cursor-pointer {actionFilter === opt
                        ? 'bg-primary text-primary-foreground border-primary'
                        : 'bg-background/60 text-muted-foreground border-border hover:bg-accent'}"
                >
                    {opt}
                </button>
            {/each}
        </div>

        <div class="overflow-x-auto max-h-96 overflow-y-auto">
            <table class="w-full text-sm">
                <thead class="text-xs text-muted-foreground border-b bg-muted/40 sticky top-0">
                    <tr>
                        <th class="text-left font-medium px-4 py-2 w-40">Time</th>
                        <th class="text-left font-medium px-4 py-2 w-32">Action</th>
                        <th class="text-left font-medium px-4 py-2 w-36">IP</th>
                        <th class="text-left font-medium px-4 py-2 w-28">User</th>
                        <th class="text-left font-medium px-4 py-2">Detail</th>
                    </tr>
                </thead>
                <tbody class="divide-y divide-border">
                    {#if filteredLogs.length === 0}
                        <tr>
                            <td colspan="5" class="px-4 py-8 text-center text-muted-foreground text-xs">
                                No action logs yet
                            </td>
                        </tr>
                    {:else}
                        {#each filteredLogs as entry (entry.id)}
                            <tr class="hover:bg-accent/40 transition-colors">
                                <td class="px-4 py-2 font-mono text-xs text-muted-foreground whitespace-nowrap">{entry.time}</td>
                                <td class="px-4 py-2">
                                    <span class="inline-block text-[11px] font-medium px-2 py-0.5 rounded-sm border {actionBadgeClass(entry.action)}">
                                        {entry.action}
                                    </span>
                                </td>
                                <td class="px-4 py-2 font-mono text-xs text-muted-foreground">{entry.ip}</td>
                                <td class="px-4 py-2 text-xs">{entry.user}</td>
                                <td class="px-4 py-2 text-xs break-all">{entry.detail}</td>
                            </tr>
                        {/each}
                    {/if}
                </tbody>
            </table>
        </div>
    </div>
</div>
