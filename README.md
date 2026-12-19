<img width="800" height="300" alt="logo" src="https://github.com/user-attachments/assets/14ca5df3-e19a-4b10-8485-0d4593584979" />

# Introduction
This is a personal project inspired by HFS by [rejetto](https://github.com/rejetto/hfs). The backend is written in C++20 with Qt 6, and the frontend is built with SvelteKit.

Both Windows and Linux builds are supported.

# Quick Review
LiliumFS is a small, fast HTTP file server that is easy to configure and run.
* Access files directly from your disk with custom source aliases and virtual directories.
* Control permissions (`See`, `Download`, `Upload`, `Delete`) per source.
* Upload (chunked over WebSocket), create folders, and delete files with permissions.
* Resumable downloads with HTTP `Range` support (`206 Partial Content` / `HEAD`).
* Stream selected files and directories on the fly as `.tar` archives.
* Realtime admin dashboard with active download/upload monitor (file name, IP, speed, progress) and live action logs over WebSocket.

# How to use
Download the latest release, extract it to a directory, and run the executable.

* Main page: `http://localhost:{config.port}`
* Admin panel & dashboard: `http://localhost:{config.port}/__/admin`

Direct connections from loopback (`localhost`, `127.0.0.1`, `[::1]`) do not require authentication for the admin panel. Requests from remote IPs or forwarded through a reverse proxy require an admin account—create your first account from `localhost` (the first created account is an admin by default).

# Config
All configuration is stored in `config.json` in the same directory as the binary:
```json
{
    "port": 9090,
    "encryption_key": "",
    "accounts": [],
    "files": [],
    "dirs": [],
    "vds": []
}
```
### port
Default port is `9090`. You can change it in `config.json` or live from the admin panel settings (the server validates and binds the new port before closing the old listener).
### encryption_key
A randomly generated bcrypt salt created on first run, used for hashing account passwords.
### accounts
List of user accounts managed in the admin panel.
### files and directories
List of disk sources added from the admin panel. Each directory has 4 permissions (`See`, `Download`, `Upload`, `Delete`), and each file has 2 (`See`, `Download`). Each rule can be set to `"Anyone"`, `"No one"`, `"Any account"`, or selected accounts.
### virtual (`vds`)
List of top-level virtual directories, each containing its own `files` and `dirs` sources.

*Side note: `/__/`, `/_app/`, and `/_static/` are reserved for API and SPA assets. Naming a source or virtual directory with one of these prefixes will route to the internal endpoint instead.*

# How to build
### Windows (MSYS2 UCRT64)
1. Install [MSYS2](https://www.msys2.org/) and open the **UCRT64** terminal.
2. Install Qt 6 static, Qt Creator, and `libarchive`:
   ```bash
   pacman -S mingw-w64-ucrt-x86_64-qt6-base \
             mingw-w64-ucrt-x86_64-qt6-static \
             mingw-w64-ucrt-x86_64-qt-creator \
             mingw-w64-ucrt-x86_64-libarchive
   ```
   *(No QCoro build is required; all static `libarchive` dependencies are configured in `LiliumFS.pro`.)*
3. Open `LiliumFS.pro` in Qt Creator (`ucrt64/bin/qtcreator.exe`), configure your UCRT64 `qt6-static` kit, and build.

For the frontend (`/client`):
1. Install Node.js, open `/client`, and run:
   ```bash
   npm install
   npm run build
   ```
   *(You can also run `npm run dev` for local frontend development; note that cross-origin login cookies won't persist when dev and backend ports differ.)*
2. Copy the contents of `/client/build` into a `/client` folder next to `LiliumFS.exe`:
   ```text
   /client        -> SvelteKit build contents
   LiliumFS.exe
   config.json
   ```

### Linux
Install Qt 6 development packages (`qmake6`, `qt6-base`, `qt6-httpserver`, `qt6-websockets`, `qt6-5compat`), `libarchive-dev`, `patchelf`, and Node.js, then run the automated build script:
```bash
chmod +x build-linux.sh
./build-linux.sh
```

Optional flags:
```bash
./build-linux.sh --skip-frontend
./build-linux.sh --output ./dist/LiliumFS-linux --qmake /usr/bin/qmake6 --jobs 8
```

The script compiles the Release binary, bundles Qt 6 and shared libraries using `linuxdeploy` + `linuxdeploy-plugin-qt`, patches `RPATH` to `$ORIGIN/lib` via `patchelf`, and builds the SvelteKit frontend into a portable directory:
```text
dist/LiliumFS-linux/
├── client/        -> SvelteKit build contents
├── lib/           -> bundled shared libraries
├── plugins/       -> bundled Qt plugins (with qt.conf)
├── LiliumFS
└── config.json    -> generated on first run
```

# API
You can check `main.cpp` for all HTTP and WebSocket routes:
* `/__/api/*` — user file browsing, upload/delete/mkdir, `.tar` streaming, and auth endpoints.
* `/__/admin/api/*` — admin management endpoints.
* `/__/ws` — WebSocket endpoint used for chunked uploads (`?path=...`) and the realtime admin dashboard (`?mode=admin`).
* `/_app/*` & `/_static/*` — reserved for SvelteKit SPA assets and runtime theme files.

# Reverse proxy
LiliumFS is designed to run behind a TLS-terminating reverse proxy such as nginx. Keep `X-Forwarded-For` enabled so the admin dashboard logs real client IPs and reverse-proxied requests cannot bypass admin authentication:
```nginx
server {
	listen       443 ssl;
	listen [::]:443 ssl;
	server_name your.domain.com;

	ssl_protocols TLSv1.2 TLSv1.3;
	ssl_certificate      /your/fullchain.pem;
	ssl_certificate_key  /your/privkey.pem;
	
	location /__/ws {
		proxy_http_version 1.1;
		proxy_set_header Upgrade $http_upgrade;
		proxy_set_header Connection "upgrade";
		
		proxy_set_header Host $host;
		proxy_set_header X-Forwarded-For $proxy_add_x_forwarded_for;
		proxy_set_header X-Forwarded-Proto $scheme;	
		
		proxy_buffering off;
		proxy_read_timeout 3600s;
		proxy_send_timeout 3600s;
		client_max_body_size 0;
		
		proxy_pass http://[::1]:9090; # or ipv4
	}

	location / {
		proxy_http_version 1.1;
		proxy_set_header Upgrade "";
		proxy_set_header Connection "keep-alive";
		proxy_set_header Host $host;
		
		proxy_set_header X-Forwarded-For $proxy_add_x_forwarded_for;
		proxy_set_header X-Forwarded-Proto $scheme;	
		proxy_buffering off;
		proxy_request_buffering off;
		proxy_cache off;
		gzip off;
		chunked_transfer_encoding on;
		proxy_read_timeout 3600s;
		proxy_send_timeout 3600s;
		send_timeout 3600s;
		keepalive_timeout 3600s; # Keep the underlying TCP pipe alive

		client_max_body_size 0;
		proxy_max_temp_file_size 0;

		proxy_pass http://[::1]:9090;
	}
}
```

# Customize UI
You can customize theme colors at `client/colors.css` (overrides Tailwind runtime CSS variables) and replace or delete `client/background.jpg`. For deeper UI customization, edit the SvelteKit source under `/client` and rebuild.

## Credits
* [qt-bcrypt](https://github.com/andreybutov/qt-bcrypt)
* [rang](https://github.com/agauniyal/rang)
* [inja](https://github.com/pantor/inja)
