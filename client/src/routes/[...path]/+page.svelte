<script lang="ts">
	import { EVENTS, rootApi, rootUrl } from "$lib/stores/globalValues";
	import { onMount } from "svelte";
    import { page } from '$app/stores';
    import {Loader2Icon, File as FileIcon, Folder, UserRound, Upload, MousePointerClick, Trash2, CircleChevronLeft, House, Package} from 'lucide-svelte'
    import { Separator } from "$lib/components/ui/separator/index.js";
	import { Progress } from "$lib/components/ui/progress/index.js";
    import * as Dialog from "$lib/components/ui/dialog/index.js";
	import Button from "$lib/components/ui/button/button.svelte";
	import Input from "$lib/components/ui/input/input.svelte";
	import Alert from "$lib/customComponents/Alert.svelte";
    import * as Breadcrumb from "$lib/components/ui/breadcrumb/index.js";
	import * as Tooltip from "$lib/components/ui/tooltip/index.js";
    import { toast, Toaster } from "svelte-sonner";
    import { authenticate, authorize, getInfo } from "$lib/auth/info";
	

    let pathSegments = $derived(
        $page.url.pathname
            .split("/")
            .filter(Boolean)
            .map((seg) => {
                try {
                    return decodeURIComponent(seg);
                } catch {
                    return seg;
                }
            })
    );
    let currentPath = $derived(pathSegments.join("/"));
    let encodedPath = $derived(pathSegments.map(encodeURIComponent).join("/"));
    let breadcrumb = $derived(pathSegments);
    let currentSources: {dirs: any[], files: any[], can_see: boolean, can_download: boolean, can_upload: boolean, can_delete: boolean, total_size: number} = $state({
        dirs: [],
        files: [],
        can_see: false,
        can_download: false,
        can_upload: false,
        can_delete: false,
        total_size: 0
    })
    let isFetching: boolean = $state(false);


    async function getSources(){
        isFetching = true;
        try {
            let result = await fetch(rootApi + "api/getSources/" + encodedPath);
            currentSources = await result.json();        
            selectedSources.files = [];
            selectedSources.dirs = [];
        } catch (error) {

        } finally {
            isFetching = false;
        }
    }

    function convertByteFormat(bytes: number){
        if(bytes < 1024) return bytes + " B";
        else if(bytes < 1024 * 1024) return (bytes / 1024).toFixed(2) + " KB";
        else if(bytes < 1024 * 1024 * 1024) return (bytes / (1024 * 1024)).toFixed(2) + " MB";
        else return (bytes / (1024 * 1024 * 1024)).toFixed(2) + " GB";
    }

    let isOpenUpload = $state(false);
    function openUpload(){
        isOpenUpload = true;
    }
    let files = $state<FileList | null>();
    let filesArray = $derived(files ? Array.from(files) : []);
    let total_size = $state(0);
    let uploadedSize =  $state(0);
    let uploadedFiles = $state(0);
    let startTime = 0;

    let lastUpdateTime = 0;
    let uploadSpeed = $state(0);
    let lastUploadedSize = 0;
    $effect(()=>{
        total_size = files ? Array.from(files).reduce((sum, f) => sum + f.size, 0) : 0
        uploadedSize = 0;
        uploadedFiles = 0;
    })

    async function startUpload(){
        if (files == null || files.length === 0) return;

        function connectWebSocket(url: string) : Promise<WebSocket> {
            return new Promise((resolve, reject) => {
                const socket = new WebSocket(url);

                socket.onopen = () => resolve(socket);
                socket.onerror = (err) => reject(err);
            });
        }

        let wsProtocol = window.location.protocol === "https:" ? "wss:" : "ws:";
        let wsUrl = wsProtocol + "//" + window.location.host + "/__/ws";
        const pendingResolvers: Record<number, { resolve: (data: any) => void; reject: (err: Error) => void }> = {};

        function rejectAllPending(reason: string) {
            for (const key of Object.keys(pendingResolvers)) {
                const k = Number(key);
                pendingResolvers[k].reject(new Error(reason));
                delete pendingResolvers[k];
            }
        }
    
        let socket: WebSocket;
        try{
            socket = await connectWebSocket(`${wsUrl}?path=${encodedPath}`);
        }catch{
            toast.error("Could not connect for upload", { duration: 5000 });
            return;
        }
        
        socket.onmessage = (event) => {
            const ret = JSON.parse(event.data);
            
            switch (ret.event){
                case EVENTS.UPLOAD_START:
                    pendingResolvers[ret.event]?.resolve(ret.data);
                    delete pendingResolvers[ret.event];
                    break;
                case EVENTS.UPLOAD_ERROR:
                    rejectAllPending(ret.data || "Upload error");
                    break;
            }
        };

        socket.onerror = () => rejectAllPending("WebSocket error");
        socket.onclose = () => rejectAllPending("WebSocket closed");
    
        function waitForEvent(event: number): Promise<any> {
            return new Promise((resolve, reject) => {
                pendingResolvers[event] = { resolve, reject };
            });
        }
    
        function readChunkAsArrayBuffer(file: File, offset: number, chunkSize: number): Promise<ArrayBuffer> {
            return new Promise((resolve, reject) => {
                const reader = new FileReader();
                const slice = file.slice(offset, offset + chunkSize);
    
                reader.onload = () => {
                    if (reader.result instanceof ArrayBuffer) {
                        resolve(reader.result);
                    } else {
                        reject(new Error('Failed to read chunk as ArrayBuffer.'));
                    }
                };
                reader.onerror = reject;
    
                reader.readAsArrayBuffer(slice);
            });
        }
        
        let error = false;
        uploadedSize = 0;
        uploadedFiles = 0;
        uploadSpeed = 0;
        const chunkSize = 16 * 1024; // 16KB
        const maxBuffered = 1024 * 1024; // 1MB backpressure cap

        startTime = performance.now();
        lastUpdateTime = startTime;
        lastUploadedSize = 0;

        try {
            for (const file of files){
                let offset = 0;
                
                socket.send(JSON.stringify({
                    event: EVENTS.UPLOAD_START, 
                    data:{
                        name: file.name, 
                        path: encodedPath, 
                        size: file.size
                    }
                }));

                await waitForEvent(EVENTS.UPLOAD_START);
                while (offset < file.size) {
                    if (socket.readyState !== WebSocket.OPEN) {
                        throw new Error("Connection closed");
                    }
                    while (socket.bufferedAmount > maxBuffered) {
                        if (socket.readyState !== WebSocket.OPEN) {
                            throw new Error("Connection closed");
                        }
                        await new Promise((r) => setTimeout(r, 10));
                    }
                    const chunk = await readChunkAsArrayBuffer(file, offset, chunkSize);
                    socket.send(chunk);
                    offset += chunk.byteLength;
                    uploadedSize += chunk.byteLength;

                    const now = performance.now();
                    const elapsedSinceLast = (now - lastUpdateTime) / 1000;
                    if (elapsedSinceLast >= 0.5) { 
                        const bytesSinceLast = uploadedSize - lastUploadedSize;
                        uploadSpeed = bytesSinceLast / elapsedSinceLast; 
                        lastUpdateTime = now;
                        lastUploadedSize = uploadedSize;
                    }
                }

                socket.send(JSON.stringify({
                    event: EVENTS.UPLOAD_COMPLETED, 
                    data: ""
                }));

                uploadedFiles += 1;
                uploadSpeed = 0;
            }
        } catch {
            error = true;
            toast.error("Upload failed", { duration: 5000 });
        } finally {
            uploadSpeed = 0;
            if (socket.readyState === WebSocket.OPEN || socket.readyState === WebSocket.CONNECTING) {
                socket.close();
            }
        }

        if (!error) {
            toast.success("Uploaded", { duration: 5000 });
        }
        await getSources();
    }

    let newDirName = $state("")
    async function makeDirectory(){
        try {
            let result = await fetch(rootApi+"api/makeDirectory", {
                method: "POST",
                headers: {
                    'Content-Type': 'application/json'
                },
                body: JSON.stringify({relative_path: encodedPath, name: newDirName})
            });

            if (result.ok){
                toast.success("Created", {
                    duration: 5000
                })
            }else{
                toast.error("Could not create new directory", {
                    duration: 5000
                })
            }
        } catch (error) {
            toast.error("Could not create new directory", {
                duration: 5000
            })
        }
        await getSources();
    }

    let isSelect = $state(false);
    
    let selectedSources : { relative_path: string; dirs: any[]; files: any[]} = $state({
        relative_path: "",
        dirs: [],
        files: []
    })

    function onSelect(){
        isSelect = !isSelect;
        selectedSources.files = [];
        selectedSources.dirs = [];
    }

    async function deleteSources(){
        selectedSources.relative_path = encodedPath;
        try {
            let result = await fetch(rootApi+"api/deleteSources", {
                method: "POST",
                headers: {
                    'Content-Type': 'application/json'
                },
                body: JSON.stringify(selectedSources)
            });

            if (result.ok) {
                toast.success("Deleted", {
                    duration: 5000
                })
            } else {
                toast.error("Could not delete sources", {
                    duration: 5000
                })
            }
        } catch (error) {
            toast.error("Could not delete sources", {
                duration: 5000
            })
        }
        await getSources();
        isSelect = false;
    }

    let isZipOpen = $state(false);
    function openZip(){
        isZipOpen = true;
    }

    async function makeZip(){
        selectedSources.relative_path = currentPath;
        if (selectedSources.files.length == 0 && selectedSources.dirs.length == 0){
            selectedSources.dirs = currentSources.dirs.map(dir => (dir.name));
            selectedSources.files = currentSources.files.map(file => (file.name));
        };

        const form = document.createElement('form');
        form.method = 'POST';
        form.action = rootApi + "api/zip";
        form.style.display = 'none';
        form.target = "_blank";
        form.enctype = "application/x-www-form-urlencoded";
        
        const input = document.createElement('input');
        input.name = 'data';
        input.value = JSON.stringify(selectedSources);
        form.appendChild(input);
        
        document.body.appendChild(form);
        form.submit();
        document.body.removeChild(form);

        toast.success("Download starting...");
        await getSources();
        isZipOpen = false;
        isSelect = false;
    }

    let isLogin = $state(false);
    let isAdmin = $state(false);
    let username = $state("");
    let isOpenUser = $state(false);

    async function checkAuth(){
        if (isLogin = await authenticate()){
            username = await getInfo();
            isAdmin = await authorize();
        }
    }

    let loginForm = $state({
        username: "",
        password: ""
    });
    
    function openUser(){
        isOpenUser = true;
    }

    let isLogining = $state(false)
    async function login(){
        isLogining = true;
        try{
            let result = await fetch(rootApi + "api/login",{
                method: "POST",
                headers:{
                    "Content-type": "application/json"
                },
                body: JSON.stringify(loginForm)
            })

            if (result.ok){
                await getSources();
                await checkAuth();
                isOpenUser = false;
            }else{
                toast.error("Invalid username or password", {
                    duration: 5000
                })
            }
        }catch{

        }
        isLogining = false;
    }

    async function logout(){
        try{
            let result = await fetch(rootApi + "api/logout",{
                method: "GET",
            })
            await getSources();
            await checkAuth();
        }catch{

        }
    }

    onMount(async () => {
        await checkAuth();
    })

    $effect(() => {
        encodedPath;
        getSources();
    })

    // $inspect(breadcrumb)
</script>

<svelte:head>
	<title>LiliumFS Home Page</title>
</svelte:head>

<Toaster
	position="top-center"
	toastOptions={{
		unstyled: true,
		classes: {
			toast: 'bg-popover border rounded-sm px-4 py-2 flex items-center gap-4',
			description: 'text-primary text-sm',
			icon: 'text-lg'
		}
	}}
/>

<Dialog.Root bind:open={isOpenUpload}>
    <Dialog.Content class="">
        <Dialog.Header>
            <Dialog.Title>Upload files</Dialog.Title>
        </Dialog.Header>
        <Dialog.Root>
            <Dialog.Trigger>
                <Button variant="secondary">Make new directory</Button>
            </Dialog.Trigger>
            <Dialog.Content class="justify-baseline">
                <Dialog.Header>
                    <Dialog.Title>Enter name for new directory</Dialog.Title>
                </Dialog.Header>
                <Input bind:value={newDirName}/>
                <Button variant="secondary" onclick={async ()=>{await makeDirectory()}}>Make</Button>
            </Dialog.Content>
        </Dialog.Root>

        <Button variant="secondary"><input bind:files type="file" multiple class="w-full" /></Button>
        {#if filesArray.length > 0}
        <div class="flex flex-col gap-2 overflow-auto max-h-96">
            {#each filesArray as file}
                <p>{file.name}</p>
            {/each}
        </div>
            <div class="flex justify-between">
                <p>{uploadedFiles}/{filesArray.length}</p>
                <div class="flex gap-4">
                    <p>{(uploadSpeed / 1024 / 1024).toFixed(2)} MB/s</p>
                    <p>{(total_size > 0 ? (uploadedSize / total_size * 100) : (uploadedFiles === filesArray.length ? 100 : 0)).toFixed(2)}%</p>
                </div>
            </div>
            <Progress value={total_size > 0 ? (uploadedSize / total_size * 100) : (uploadedFiles === filesArray.length ? 100 : 0)} max={100} class="" />
        {/if}
        
        <Button variant="secondary" onclick={startUpload}>Start</Button>
    </Dialog.Content>
</Dialog.Root>

<!-- zip -->
<Dialog.Root bind:open={isZipOpen}>
    <Dialog.Content class="">
        <Dialog.Header>
            <Dialog.Title>Create tar.gz</Dialog.Title>
        </Dialog.Header>
        {#if selectedSources.dirs.length == 0 && selectedSources.files.length == 0}
            <p>You have not selected any files or directories, so all files and directories will be included in the tar.gz file.</p>
        {:else}
            <p>Are you sure you want to create a tar.gz file for {selectedSources.dirs.length} directories and {selectedSources.files.length} files?</p>
        {/if}
        <Button variant="secondary" onclick={async () => await makeZip()}>Yes</Button>
    </Dialog.Content>
</Dialog.Root>

<!-- user panel -->
<Dialog.Root bind:open={isOpenUser}>
    <Dialog.Content class="" onkeydown={async (e)=>{ if (!isLogin && e.key === "Enter") await login();}}>
        <Dialog.Header>
            {#if isLogin}
                <Dialog.Title>Welcome, {username}</Dialog.Title>
            {:else}
                <Dialog.Title>Login</Dialog.Title>
            {/if}
        </Dialog.Header>
        
        {#if isLogin}
            <div class="flex gap-2">
                <Button variant="ghost" onclick={async ()=>{ await logout()}}>Logout</Button>
                {#if isAdmin}
                    <Button variant="secondary" onclick={()=>{window.open("/__/admin/", '_blank', 'noopener,noreferrer')}}>Admin panel</Button>
                {/if}
            </div>
        {:else}
            <div class="flex flex-col gap-4">
                <Input bind:value={loginForm.username} placeholder="Username"/>
                <Input bind:value={loginForm.password} type="password" placeholder="Password"/>
            </div>
            {#if isLogining}
                <div class="flex justify-end">
                    <Button variant="secondary" disabled><Loader2Icon class="animate-spin"/> Login</Button>
                </div>
            {:else}
                <div class="flex justify-end">
                    <Button variant="secondary" onclick={async ()=>{await login()}}>Login</Button>
                </div>
            {/if}
        {/if}
        
    </Dialog.Content>
</Dialog.Root>

<div class="w-screen h-screen flex flex-col justify-center items-center">
    <div class="w-2/3">
        <div class="flex mt-4 gap-2 transition-all ">
            <Button variant="secondary" onclick={openUser} class="transition-all">
                <UserRound/>
                <span class="hidden sm:inline">
                    {#if isLogin}
                        {username}
                    {:else}
                        Login
                    {/if}
                </span>
            </Button>
            {#if currentSources.can_upload}
                <Button variant="secondary" onclick={openUpload} class="transition-all">
                    <Upload/>
                    <span class="hidden sm:inline">Upload</span>
                </Button>
            {/if}
            <Button variant="secondary" onclick={onSelect} class="transition-all">
                <MousePointerClick/>
                <span class="hidden sm:inline">Select</span>
            </Button>
            {#if isSelect}
                {#if currentSources.can_delete}
                <Alert bindFunction={deleteSources} trigger_title="Delete">
                    {#snippet icon()}
                    <Trash2/>
                    {/snippet}
                </Alert>
                {/if}
            {/if}
            {#if currentSources.can_download}
                <Tooltip.Provider>
                <Tooltip.Root>
                    <Tooltip.Trigger>
                        <Button variant="secondary" onclick={openZip} class="transition-all">
                            <Package/>
                            <span class="hidden sm:inline">Tar.gz</span>
                        </Button>
                    </Tooltip.Trigger>
                    <Tooltip.Content>
                        <p>Pack selected or entire directory into tar, then download.</p>
                    </Tooltip.Content>
                </Tooltip.Root>
                </Tooltip.Provider>
                
            {/if}
        </div>
    
        <Breadcrumb.Root class="my-4">
            <Breadcrumb.List>
                <Breadcrumb.Item>
                    <Breadcrumb.Link href={"/"+breadcrumb.slice(0, -1).map(encodeURIComponent).join("/")}><CircleChevronLeft/></Breadcrumb.Link>
                </Breadcrumb.Item>
                
                <Breadcrumb.Item>
                    <Breadcrumb.Link href="/"><House/></Breadcrumb.Link>
                </Breadcrumb.Item>
                
                {#each breadcrumb as path, index}
                    <Breadcrumb.Item class="bg-primary-foreground px-2 py-0.5 rounded-sm">
                        <Breadcrumb.Link class="text-md" href={"/"+breadcrumb.slice(0, index+1).map(encodeURIComponent).join("/")}>{path}</Breadcrumb.Link>
                    </Breadcrumb.Item>
                    
                {/each}
            </Breadcrumb.List>
        </Breadcrumb.Root>
    </div>
    <div class="w-full flex-1 overflow-auto flex justify-center">
        <div class="w-2/3">
            
            {#if isFetching}
                <div class="flex justify-center items-center h-full">
                    <Loader2Icon class="animate-spin"/>
                </div>
            {:else}
                <div class=" flex flex-col m-auto w-full">
                    {#each currentSources.dirs as dir}
                    <div role="none" class="flex flex-1 items-center break-words gap-2">
                        {#if isSelect}
                            <input type="checkbox" name="path" value={dir.name} bind:group={selectedSources.dirs}>
                        {/if}
                        <a href={"/" + (encodedPath ? encodedPath + "/" : "") + encodeURIComponent(dir.name)} class="w-full break-words p-2 rounded-sm flex items-center justify-between gap-2 hover:bg-accent flex-wrap">
                            <div class="flex items-center gap-2">
                                <Folder class="shrink-0"/>
                                <span>{dir.name}</span>
                            </div>
                            {#if dir.time}
                                <div class="flex items-center gap-2 text-sm">                   
                                    <span class="text-muted-foreground">{(new Date(dir.time)).toLocaleString()}</span>
                                </div>
                            {/if}
                        </a>
                    </div>
                    <Separator class="m-0"/>
                    {/each}
        
                    {#each currentSources.files as file}
                    <div role="none" class="flex flex-1 items-center break-words gap-2">
                        {#if isSelect}
                            <input type="checkbox" name="path" value={file.name} bind:group={selectedSources.files}>
                        {/if}
                        <a href={rootUrl + (encodedPath ? encodedPath + "/" : "") + encodeURIComponent(file.name)} target="_blank" class="w-full break-words p-2 rounded-sm flex items-center justify-between gap-2 hover:bg-accent flex-wrap">
                            <div class="flex items-center gap-2">
                                <FileIcon class="shrink-0"/>
                                <span>{file.name}</span>
                            </div>
                            <div class="flex items-center gap-2 text-sm">
                                <span class="text-muted-foreground">{convertByteFormat(file.size)}</span>                      
                                <span class="text-muted-foreground">{(new Date(file.time)).toLocaleString()}</span>
                            </div>
                        </a>
                    </div>
                        <Separator class="m-0"/>
                    {/each}
                </div>
            {/if}
        </div>
    </div>
    <div class="h-10 w-full border-t-1 border-t-secondary bg-sidebar-accent/80">
        <div class="w-full h-full flex items-center justify-between flex-wrap gap-2 px-4 py-2">
                    
            <p class="text-md text-muted-foreground">{currentSources.dirs.length} dirs, {currentSources.files.length} files, {convertByteFormat(currentSources.total_size)}</p>
        </div>
    </div>
</div>



<style>
    .break-words{
        word-break: break-word;
    }
</style>
