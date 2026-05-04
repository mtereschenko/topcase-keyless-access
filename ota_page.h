#pragma once

#include <Arduino.h>
#include <WebServer.h>

class OtaPage {
public:
  static void serve(WebServer &server, const String &ssid, const String &authLabel, uint32_t windowMinutes) {
    String html(FPSTR(kTemplate));
    html.replace(F("__SSID__"), escapeHtml(ssid));
    html.replace(F("__AUTH__"), escapeHtml(authLabel));
    html.replace(F("__WINDOW__"), String(windowMinutes));
    server.send(200, "text/html; charset=utf-8", html);
  }

private:
  static String escapeHtml(const String &value) {
    String escaped;
    escaped.reserve(value.length() + 8);

    for (size_t i = 0; i < value.length(); ++i) {
      switch (value[i]) {
        case '&':
          escaped += F("&amp;");
          break;
        case '<':
          escaped += F("&lt;");
          break;
        case '>':
          escaped += F("&gt;");
          break;
        case '"':
          escaped += F("&quot;");
          break;
        case '\'':
          escaped += F("&#39;");
          break;
        default:
          escaped += value[i];
          break;
      }
    }

    return escaped;
  }

  static constexpr char kTemplate[] PROGMEM = R"HTML(<!doctype html>
<html lang="en">
<head>
  <meta charset="utf-8">
  <meta name="viewport" content="width=device-width,initial-scale=1,viewport-fit=cover">
  <title>Ducati OTA</title>
  <style>
    :root {
      --red: #d0021b;
      --red-dark: #8d0012;
      --line: rgba(255, 255, 255, 0.1);
      --line-strong: rgba(255, 255, 255, 0.18);
      --text: #f5f5f5;
      --muted: #b8b8b8;
      --ok: #f7f7f7;
      --err: #ff9d96;
      --panel: rgba(14, 14, 14, 0.96);
    }

    * { box-sizing: border-box; }

    html, body {
      margin: 0;
      min-height: 100%;
      background:
        radial-gradient(circle at top, rgba(208, 2, 27, 0.16), transparent 36%),
        linear-gradient(180deg, #040404 0%, #0a0a0a 48%, #111 100%);
      color: var(--text);
      font-family: -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, Helvetica, Arial, sans-serif;
      overflow-x: hidden;
    }

    body::before,
    body::after {
      content: "";
      position: fixed;
      inset: -20%;
      pointer-events: none;
      z-index: 0;
    }

    body::before {
      background:
        repeating-linear-gradient(
          118deg,
          transparent 0 20px,
          rgba(255, 255, 255, 0.018) 20px 24px,
          transparent 24px 62px
        );
      animation: background-drift 18s linear infinite;
    }

    body::after {
      background:
        linear-gradient(
          118deg,
          transparent 0 32%,
          rgba(208, 2, 27, 0.1) 32% 38%,
          transparent 38% 100%
        );
      animation: accent-sweep 9s ease-in-out infinite;
    }

    main {
      position: relative;
      z-index: 1;
      min-height: 100vh;
      display: grid;
      place-items: center;
      padding: 24px 16px;
    }

    .shell {
      width: min(580px, 100%);
      animation: shell-rise 500ms ease-out;
    }

    .brand {
      display: flex;
      justify-content: space-between;
      align-items: end;
      gap: 16px;
      margin-bottom: 18px;
    }

    .brand h1 {
      margin: 0;
      font-size: clamp(28px, 6vw, 42px);
      line-height: 0.95;
      font-weight: 800;
      letter-spacing: 0.04em;
      text-transform: uppercase;
      text-shadow: 0 0 24px rgba(208, 2, 27, 0.18);
    }

    .brand p {
      margin: 0;
      max-width: 240px;
      color: var(--muted);
      font-size: 14px;
      line-height: 1.45;
      text-align: right;
    }

    .panel {
      position: relative;
      overflow: hidden;
      border: 1px solid var(--line);
      border-radius: 8px;
      background: linear-gradient(180deg, rgba(24, 24, 24, 0.98), var(--panel));
      box-shadow: 0 24px 60px rgba(0, 0, 0, 0.46);
      isolation: isolate;
    }

    .panel::before,
    .panel::after {
      content: "";
      position: absolute;
      inset: 0;
      pointer-events: none;
      z-index: -1;
    }

    .panel::before {
      background: linear-gradient(90deg, transparent, rgba(255, 255, 255, 0.06), transparent);
      transform: translateX(-100%);
      animation: panel-sheen 6s linear infinite;
    }

    .panel::after {
      background:
        linear-gradient(180deg, rgba(255, 255, 255, 0.03), transparent 24%),
        linear-gradient(90deg, rgba(208, 2, 27, 0.09), transparent 22%, transparent 78%, rgba(255, 255, 255, 0.04));
      opacity: 0.8;
    }

    .ribbon {
      height: 6px;
      background: linear-gradient(90deg, var(--red) 0%, #ff3d2f 42%, #f1f1f1 72%, var(--red) 100%);
      background-size: 200% 100%;
      animation: ribbon-flow 8s linear infinite;
    }

    .content {
      padding: 22px 20px 20px;
    }

    .meta {
      display: grid;
      grid-template-columns: repeat(2, minmax(0, 1fr));
      gap: 12px 16px;
      margin-bottom: 20px;
    }

    .meta div {
      padding-bottom: 12px;
      border-bottom: 1px solid var(--line);
    }

    .meta span {
      display: block;
      margin-bottom: 6px;
      color: var(--muted);
      font-size: 12px;
      letter-spacing: 0.08em;
      text-transform: uppercase;
    }

    .meta strong {
      display: block;
      font-size: 15px;
      font-weight: 700;
      word-break: break-word;
    }

    .live {
      display: inline-flex;
      align-items: center;
      gap: 8px;
      margin-bottom: 16px;
      color: #dadada;
      font-size: 12px;
      letter-spacing: 0.08em;
      text-transform: uppercase;
    }

    .live::before {
      content: "";
      width: 10px;
      height: 10px;
      border-radius: 3px;
      background: linear-gradient(180deg, #ff5c42, var(--red));
      box-shadow: 0 0 0 rgba(208, 2, 27, 0.35);
      animation: badge-pulse 2.4s ease-in-out infinite;
    }

    form { margin: 0; }

    .picker {
      display: block;
      margin-bottom: 14px;
      padding: 18px 16px;
      border: 1px dashed rgba(255, 255, 255, 0.18);
      border-radius: 8px;
      background: rgba(255, 255, 255, 0.03);
      transition: border-color 160ms ease, background 160ms ease;
    }

    .picker:focus-within {
      border-color: rgba(255, 255, 255, 0.34);
      background: rgba(255, 255, 255, 0.045);
    }

    .picker input {
      width: 100%;
      display: block;
      color: var(--text);
      font: inherit;
    }

    .picker small {
      display: block;
      margin-top: 8px;
      color: var(--muted);
      font-size: 13px;
      line-height: 1.4;
    }

    button {
      width: 100%;
      border: 0;
      border-radius: 8px;
      padding: 14px 16px;
      color: #fff;
      font: inherit;
      font-weight: 700;
      background: linear-gradient(180deg, #e10600, #99000f);
      box-shadow:
        inset 0 1px 0 rgba(255, 255, 255, 0.12),
        0 8px 18px rgba(141, 0, 18, 0.28);
      transition: transform 160ms ease, box-shadow 160ms ease, opacity 160ms ease;
    }

    button:not(:disabled):active {
      transform: translateY(1px);
      box-shadow:
        inset 0 1px 0 rgba(255, 255, 255, 0.12),
        0 4px 10px rgba(141, 0, 18, 0.24);
    }

    button:disabled {
      opacity: 0.55;
      box-shadow: none;
    }

    .progress {
      position: relative;
      margin: 16px 0 10px;
      height: 10px;
      border-radius: 999px;
      overflow: hidden;
      border: 1px solid var(--line);
      background: #202020;
    }

    .bar {
      position: relative;
      width: 0%;
      height: 100%;
      background: linear-gradient(90deg, var(--red-dark), var(--red), #ff5c42);
      transition: width 0.16s ease;
    }

    .bar::after {
      content: "";
      position: absolute;
      inset: 0;
      background: linear-gradient(90deg, transparent, rgba(255, 255, 255, 0.34), transparent);
      transform: translateX(-100%);
      animation: bar-shimmer 1.8s linear infinite;
    }

    .status {
      min-height: 24px;
      color: #dedede;
      font-size: 14px;
      line-height: 1.5;
    }

    .status.ok { color: var(--ok); }
    .status.err { color: var(--err); }

    .note {
      margin: 16px 0 0;
      color: var(--muted);
      font-size: 13px;
      line-height: 1.5;
    }

    footer {
      margin-top: 14px;
      color: #909090;
      font-size: 12px;
      text-align: center;
    }

    code {
      font-family: ui-monospace, SFMono-Regular, Menlo, Consolas, monospace;
      color: #fff;
    }

    @keyframes shell-rise {
      from { opacity: 0; transform: translateY(8px); }
      to { opacity: 1; transform: translateY(0); }
    }

    @keyframes ribbon-flow {
      from { background-position: 0% 50%; }
      to { background-position: 200% 50%; }
    }

    @keyframes panel-sheen {
      0% { transform: translateX(-120%); }
      55% { transform: translateX(120%); }
      100% { transform: translateX(120%); }
    }

    @keyframes badge-pulse {
      0%, 100% { box-shadow: 0 0 0 0 rgba(208, 2, 27, 0.34); }
      50% { box-shadow: 0 0 0 8px rgba(208, 2, 27, 0); }
    }

    @keyframes bar-shimmer {
      from { transform: translateX(-130%); }
      to { transform: translateX(130%); }
    }

    @keyframes background-drift {
      from { transform: translate3d(-3%, 0, 0); }
      to { transform: translate3d(3%, 0, 0); }
    }

    @keyframes accent-sweep {
      0%, 100% { transform: translate3d(-4%, -2%, 0); opacity: 0.46; }
      50% { transform: translate3d(4%, 2%, 0); opacity: 0.18; }
    }

    @media (max-width: 480px) {
      .brand { display: block; }
      .brand p {
        margin-top: 8px;
        max-width: none;
        text-align: left;
      }
      .meta { grid-template-columns: 1fr; }
    }
  </style>
</head>
<body>
  <main>
    <section class="shell">
      <div class="brand">
        <h1>Ducati OTA</h1>
        <p>Upload a firmware <code>.bin</code> from Files. The lock stays open while the update runs.</p>
      </div>

      <div class="panel">
        <div class="ribbon"></div>
        <div class="content">
          <div class="live">Access Point Live</div>

          <div class="meta">
            <div><span>Wi-Fi</span><strong>__SSID__</strong></div>
            <div><span>Open In Safari</span><strong>http://192.168.4.1/</strong></div>
            <div><span>Sign In</span><strong>__AUTH__</strong></div>
            <div><span>Rollback</span><strong>Enabled after reboot verification</strong></div>
          </div>

          <form id="upload-form">
            <label class="picker">
              <input id="firmware" name="firmware" type="file" accept=".bin,application/octet-stream" required>
              <small id="file-hint">Choose the firmware binary from Files.</small>
            </label>
            <button id="install" type="submit">Install Update</button>
          </form>

          <div class="progress" aria-hidden="true"><div class="bar" id="bar"></div></div>
          <div class="status" id="status">Ready for upload.</div>
          <p class="note">The OTA window stays open for __WINDOW__ minutes. Two presses cancel before an update starts. After a successful upload the board restarts and validates the new image.</p>
        </div>
      </div>

      <footer>Keep the phone on this Wi-Fi until the reboot starts.</footer>
    </section>
  </main>

  <script>
    (() => {
      const form = document.getElementById('upload-form');
      const fileInput = document.getElementById('firmware');
      const fileHint = document.getElementById('file-hint');
      const button = document.getElementById('install');
      const status = document.getElementById('status');
      const bar = document.getElementById('bar');

      fileInput.addEventListener('change', () => {
        const file = fileInput.files && fileInput.files[0];
        fileHint.textContent = file ? file.name : 'Choose the firmware binary from Files.';
      });

      form.addEventListener('submit', (event) => {
        event.preventDefault();
        const file = fileInput.files && fileInput.files[0];
        if (!file) {
          status.textContent = 'Choose a .bin file first.';
          status.className = 'status err';
          return;
        }

        const data = new FormData();
        data.append('firmware', file, file.name);

        button.disabled = true;
        fileInput.disabled = true;
        status.textContent = 'Uploading...';
        status.className = 'status';
        bar.style.width = '0%';

        const xhr = new XMLHttpRequest();
        xhr.open('POST', '/update', true);

        xhr.upload.onprogress = (e) => {
          if (!e.lengthComputable) return;
          const percent = Math.min(100, Math.round((e.loaded / e.total) * 100));
          bar.style.width = percent + '%';
          status.textContent = percent < 100 ? ('Uploading ' + percent + '%...') : 'Finishing update...';
        };

        xhr.onload = () => {
          const ok = xhr.status >= 200 && xhr.status < 300;
          const message = xhr.responseText || (ok ? 'Update complete. Rebooting...' : 'Update failed.');
          status.textContent = message;
          status.className = ok ? 'status ok' : 'status err';
          if (ok) {
            bar.style.width = '100%';
            return;
          }
          button.disabled = false;
          fileInput.disabled = false;
        };

        xhr.onerror = () => {
          status.textContent = 'Connection lost during upload.';
          status.className = 'status err';
          button.disabled = false;
          fileInput.disabled = false;
        };

        xhr.send(data);
      });
    })();
  </script>
</body>
</html>)HTML";
};
