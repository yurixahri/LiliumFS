<script lang="ts">
	import { rootApi } from "$lib/stores/globalValues";
    import { Input } from "$lib/components/ui/input/index.js";
    import { Button } from "$lib/components/ui/button/index.js";
	import { onMount } from "svelte";
	import { Toaster } from "svelte-sonner";

    let settings = $state({
        port: 0,
    });

    let changingSettings = $state({
        port: 0,
    });
    async function getSettings(){
        try {
            let result = await fetch(rootApi + "admin/api/getSettings");
            const data = await result.json();
            settings = { ...data };
            changingSettings = { ...data };
        } catch (error) {
            
        }
    }

    async function changeSettings() {
        try{
            const payload = { ...changingSettings, port: Number(changingSettings.port) };
            let result = await fetch(rootApi + "admin/api/changeSettings", {
                method: "POST",
                headers: {
                    "Content-Type": "application/json",
                },
                body: JSON.stringify(payload),
            })

            if (result.ok){
                if (payload.port != settings.port) {
                    settings = { ...payload };
                    alert("Port changed, please change the port in url or in your reverse proxy config");
                    return;
                }
            } else {
                const message = await result.text();
                alert(message || "Failed to change settings");
            }
            await getSettings();
        }catch(error){
            alert("Failed to change settings");
        }
    }

    onMount(async () => {
        await getSettings();
    });
</script>

<div class="px-4 pb-4">
    <h1 class="mb-4">Settings</h1>
    <div class="my-2">
        <h3>Port</h3>
        <Input bind:value={changingSettings.port} type="number" placeholder="Port"></Input>
    </div>
    <div class="flex justify-end">
        <Button variant="secondary" 
        disabled={JSON.stringify(settings) == JSON.stringify(changingSettings)} 
        onclick={async ()=>{await changeSettings()}}>Save</Button>
    </div>
</div>