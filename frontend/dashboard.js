(() => {
    if (window.openCreatorDashboardLoaded) return;
    window.openCreatorDashboardLoaded = true;

    const API = new URL("/api/dashboard", document.currentScript.src).href;
    const PLUGINS_API = new URL("/api/plugins", document.currentScript.src).href;
    const REPORT_API = new URL("/api/plugins/report", document.currentScript.src).href;
    const SYNC_API = new URL("/api/synchronization", document.currentScript.src).href;
    const COMMANDS_API = new URL("/api/oc-commands", document.currentScript.src).href;
    const JOB_API = new URL("/api/plugin-job", document.currentScript.src).href;
    const TOUCH_API = new URL("/api/happyscreen", document.currentScript.src).href;
    const SBC_API = new URL("/api/sbc-plugins", document.currentScript.src).href;
    let panel;
    let refreshTimer;

    const el = (tag, cls, value) => {
        const node = document.createElement(tag);
        if (cls) node.className = cls;
        if (value !== undefined) node.textContent = value;
        return node;
    };

    const section = (parent, title) => {
        const block = el("section", "oc-section");
        const sectionIds = {
            "Printer": "oc-printer",
            "Data Synchronization": "oc-synchronization",
            "Counters": "oc-synchronization",
            "Temperatures": "oc-temperatures",
            "MCU boards": "oc-mcus",
            "SOC Plugins": "oc-plugins"
        };
        if (sectionIds[title]) block.id = sectionIds[title];
        block.appendChild(el("h3", "", title));
        parent.appendChild(block);
        return block;
    };

    const row = (parent, label, value, state, extraClass) => {
        const line = el("div", "oc-row");
        if (extraClass) line.classList.add(extraClass);
        line.appendChild(el("span", "oc-label", label));
        const result = el("span", "oc-value", value);
        if (state) result.classList.add("oc-" + state);
        line.appendChild(result);
        parent.appendChild(line);
    };

    const addressRow = (parent, kind, ip, online) => {
        const line = el("div", "oc-row");
        line.dataset.host = kind;
        const label = el("span", "oc-label");
        label.appendChild(document.createTextNode(`${kind} IP:`));
        line.appendChild(label);
        line.appendChild(el("span", `oc-value oc-${online ? "good" : "bad"}`, ip || "Unavailable"));
        parent.appendChild(line);
    };

    const addressRows = (parent, data) => {
        const network = data.network || {};
        keepAddresses(data);
        addressRow(parent, "SBC", network.radxa_ip, !!data.external_host?.reachable);
        addressRow(parent, "SOC", network.creator_ip, !!network.creator_ip);
    };

    // Updates only the address and print state rows, without redrawing the page.
    async function refreshAddresses() {
        try {
            const response = await fetch(API, { cache: "no-store" });
            if (!response.ok) return;
            const fresh = el("div");
            const data = await response.json();
            addressRows(fresh, data);
            const stateValue = document.querySelector("[data-print-state] .oc-value");
            if (stateValue) {
                stateValue.textContent = printState(data.printer?.print);
                showRemote(stateValue.closest("article"), data);
            }
            for (const line of Array.from(fresh.children)) {
                document.querySelector(`.oc-row[data-host="${line.dataset.host}"]`)
                    ?.replaceWith(line);
            }
        } catch (_) {}
    }

    const printState = print => {
        const state = print?.state || "Unknown";
        return ["printing", "paused"].includes(state) && Number.isFinite(print.progress)
            ? `${state} (${Math.floor(print.progress * 100)}%)`
            : state;
    };

    // ramKb: the memory of the plugin alone. ramTreeKb: what would be free without it. A second line only if it says something more.
    function ramLines(card, p) {
        card.appendChild(el("small", "oc-pl-ram", p.ramKb == null ? "RAM: not running" : `RAM ${fmtRam(p.ramKb)}`));
        if (p.ramKb == null || !(p.ramTreeKb > p.ramKb + 32)) return;
        const all = el("small", "oc-pl-ram", `RAM with its own libraries and launched programs ${fmtRam(p.ramTreeKb)}`);
        all.title = "What would be free without this plugin: its memory, that of the programs it launched, and the files only it uses. Shared libraries are not counted.";
        card.appendChild(all);
    }

    const MINE = "opencreatorsoc.local";
    // The names in the links of the plugins are only labels: the browser gets the address, no mDNS needed.
    const addresses = {};
    const keepAddresses = data => {
        const n = data?.network || {};
        if (n.creator_ip) addresses["opencreatorsoc.local"] = n.creator_ip;
        if (n.radxa_ip) addresses["opencreatorsbc.local"] = n.radxa_ip;
    };
    // The tick "local names": the names instead of the addresses, but only the names that this device really finds.
    const names = { on: false, count: 0, found: {}, tried: 0, known: false };
    const hostOf = name => (names.on && names.found[name] ? name : addresses[name]);
    const byIp = link => String(link || "").replace(/^(https?:\/\/)([^:/]+)(?=[:/]|$)/i, (all, scheme, host) => {
        const name = /^opencreators(?:oc|bc)\.local$/i.test(host) ? host.toLowerCase()
            : Object.keys(addresses).find(key => addresses[key] === host);
        return name ? scheme + (hostOf(name) || (name === MINE ? location.hostname : name)) : all;
    });

    // "switches" in the json of a plugin of the SBC: an on/off for each, kept on the board of the SBC
    function addSwitches(p, actions) {
        const all = (p.installed && Array.isArray(p.switches)) ? p.switches : [];
        const drawn = new Map();
        const draw = () => {
            for (const [one, { label, box, line }] of drawn) {
                box.checked = !!one.on;
                label.hidden = !!one.needs && !all.some(other => other.key === one.needs && other.on);
                line.hidden = label.hidden || !one.on || !one.show;
                line.textContent = String(one.show || "").replace("{ip}", addresses["opencreatorsbc.local"]
                    || (MINE === "opencreatorsbc.local" ? location.hostname : "<SBC IP>"));
            }
        };
        const save = async (one, on) => {
            const response = await fetch("/api/sbc/data/" + encodeURIComponent(one.key), {
                method: "POST", headers: { "Content-Type": "text/plain" }, body: on ? "1" : "0"
            });
            if (!response.ok) throw new Error(`HTTP ${response.status}`);
            one.on = on;
        };
        for (const one of all) {
            const label = el("label", "oc-switch");
            const box = el("input");
            box.type = "checkbox";
            box.setAttribute("role", "switch");
            box.addEventListener("change", async () => {
                const on = box.checked;
                box.disabled = true;
                try {
                    // those that need this one go off with it
                    if (!on) for (const other of all) if (other.needs === one.key && other.on) await save(other, false);
                    await save(one, on);
                } catch (problem) {
                    window.alert(`Not saved: ${problem.message}`);
                }
                box.disabled = false;
                draw();
            });
            label.append(box, el("span", "oc-switch-slide"), document.createTextNode(one.label));
            const line = el("div", "oc-switch-show");
            drawn.set(one, { label, box, line });
            actions.append(label, line);
        }
        draw();
    }

    const nameList = () => [...new Set([MINE, ...Object.keys(addresses)])].sort().reverse();

    async function tryNames() {
        names.tried = Date.now();
        await Promise.all(nameList().map(async name => {
            const stop = new AbortController();
            const timer = window.setTimeout(() => stop.abort(), 5000);
            try {
                await fetch(`http://${name}:8765/api/data/local-names`, { mode: "no-cors", cache: "no-store", signal: stop.signal });
                names.found[name] = true;
            } catch (_) {
                names.found[name] = false;
            }
            window.clearTimeout(timer);
        }));
    }

    async function loadNames() {
        try {
            const response = await fetch("/api/data/local-names", { cache: "no-store" });
            if (!response.ok && response.status !== 404) return;
            const got = response.ok ? /^([01]) (\d{1,9})$/.exec((await response.json()).value) : null;
            const on = !!got && got[1] === "1";
            if (on !== names.on) { names.found = {}; names.tried = 0; }
            names.on = on;
            names.count = got ? Number(got[2]) : 0;
            names.known = true;
        } catch (_) {
            return;
        }
        drawNames();
        if (names.on && Date.now() - names.tried > (nameList().every(name => names.found[name]) ? 60000 : 8000)) {
            await tryNames();
            drawNames();
        }
    }

    function drawNames() {
        const line = document.getElementById("oc-names-row");
        if (!line) return;
        const box = line.querySelector("input");
        box.checked = names.on;
        box.disabled = !names.known;
        const said = name => (names.found[name] === undefined ? "looking for it…" : names.found[name] ? "found" : "not found, using the IP");
        line.querySelector("small").textContent = names.on
            ? nameList().map(name => `${name}: ${said(name)}`).join(" · ")
            : "Off: the links use the IP addresses.";
        relink();
    }

    const relink = () => drawPluginLinks();

    function namesRow(parent) {
        const line = el("div", "oc-names-row");
        line.id = "oc-names-row";
        const label = el("label");
        const box = el("input");
        box.type = "checkbox";
        box.addEventListener("change", async () => {
            box.disabled = true;
            try {
                const response = await fetch("/api/data/local-names", {
                    method: "POST", headers: { "Content-Type": "text/plain" }, body: `${box.checked ? 1 : 0} ${names.count + 1}`
                });
                if (!response.ok) throw new Error(`HTTP ${response.status}`);
            } catch (problem) {
                window.alert(`Not saved: ${problem.message}`);
            }
            await loadNames();
            // the two machines need some seconds to start answering
            if (names.on) for (const wait of [9000, 18000, 30000]) window.setTimeout(loadNames, wait);
        });
        label.append(box, document.createTextNode(" Try opencreatorsoc.local and opencreatorsbc.local instead of the IP addresses"));
        line.append(label, el("small"));
        parent.appendChild(line);
        drawNames();
        loadNames();
    }

    // In tunneled mode Klipper runs on the other side: link to its Mainsail.
    const showRemote = (info, data) => {
        if (data.soc?.mode !== "tunneled") return;
        const host = (addresses["opencreatorsbc.local"] && hostOf("opencreatorsbc.local")) || "opencreatorsbc.local";
        for (const line of info.querySelectorAll("[data-remote] .oc-value")) {
            const link = el("a", "", "On SBC ↗");
            link.href = `${window.location.protocol}//${host}/`;
            link.target = "_blank";
            link.rel = "noopener";
            link.title = "Open the On SBC Mainsail";
            link.style.color = "inherit";
            line.className = "oc-value oc-good";
            line.replaceChildren(link);
        }
    };

    const temperature = value =>
        value && Number.isFinite(value.temperature)
            ? `${value.temperature.toFixed(1)} °C`
            : "Unavailable";

    function createPanel() {
        const panel = el("main", "oc-panel");
        const content = el("div", "oc-content");

        content.id = "oc-dashboard-content";
        content.appendChild(el("p", "oc-loading", "Loading dashboard…"));

        panel.appendChild(content);
        document.body.appendChild(panel);
    }



    // Web pages of the plugins: the ones of this machine first, then, darker, the ones on the SBC.
    let ownLinks = [];

    function renderPluginLinks(parent, plugins) {
        ownLinks = plugins || [];
        // Not a <section>: the page layout counts sections by position.
        const bar = el("nav", "oc-plugin-links");
        bar.id = "oc-plugin-links";
        parent.appendChild(bar);
        drawPluginLinks();
    }

    function drawPluginLinks() {
        const bar = document.getElementById("oc-plugin-links");
        if (!bar) return;
        const seen = new Set();
        const buttons = [];
        const add = (item, sbc) => {
            const link = byIp(item.open_link);
            if (!/^https?:\/\//i.test(link) || seen.has(link)) return;
            seen.add(link);
            const button = el("a", sbc ? "oc-plugin-link oc-plugin-link-sbc" : "oc-plugin-link", item.name || item.id);
            button.href = link;
            button.target = "_blank";
            button.rel = "noopener noreferrer";
            if (sbc) button.title = "On the SBC";
            buttons.push(button);
        };
        ownLinks.forEach(item => add(item, false));
        (sbcData?.plugins || []).filter(item => item.installed !== false).forEach(item => add(item, true));
        bar.replaceChildren(...buttons);
        bar.style.display = buttons.length ? "" : "none";
    }

    // the author, always: from the lists or the plugin itself, else the owner of its repository
    const authorOf = p => p.author || (/github\.com[/:]([^/]+)\//.exec(p.url || p.repository || "") || [])[1] || "";

    // Where a plugin is listed: OpenCreator's catalog (official or not) comes first, "Own" is only in our list.
    const SOURCES = {
        official: ["Official", "green", "In OpenCreator's catalog, made or checked by its team"],
        unofficial: ["Unofficial", "gray", "In OpenCreator's catalog, not reviewed by its team"],
        own: ["Own", "purple", "From pappicio's own list, not in OpenCreator's catalog"]
    };
    function sourceBadge(p, badge) {
        const source = SOURCES[p.source || (p.official && p.kind !== "manager" ? "official" : "")];
        if (source) badge(source[0], source[1]).title = source[2];
    }

    const FILTERS = [
        ["all", "All", () => true],
        ["inst", "Installed", p => p.installed],
        ["upd", "To update", p => p.update === "update"],
        ["out", "Not in catalog", p => p.installed && !p.catalog],
        ["avail", "Available", p => !p.installed && !twinOf(p)],
        ["broken", "Broken", p => p.state === "BROKEN"],
        ["down", "Stopped", p => (p.services || []).some(x => x.state !== "running")]
    ];
    let urlDraft = "";          // the URL being typed survives the dashboard refresh
    let jobOpen = false;
    let report = null;
    let reportFilter = "all";
    let reportMessage = "";
    let reportBusy = false;

    // Plugins made in two versions, one for each machine, of which only one is installed: SOC id -> SBC id.
    // Not here: the pairs that need both (mDNS, macro importer...).
    const TWINS = {
        "oc-wled": "oc-tunneled-wled",
        "oc-spaghetti": "oc-tunneled-spaghetti",
        "opencreator_notifier": "oc-tunneled-notifier",
        "opencreator_power_manager": "oc-tunneled-power-manager",
        "oc-cfg-sync": "oc-tunneled-cfg-sync",
        "display-manager": "oc-tunneled-display-manager",
        "oc-midi": "oc-tunneled-midi",
        "oc-jukebox": "oc-tunneled-jukebox",
        "oc-wireguard": "oc-tunneled-wireguard"
    };
    // the version on the SBC of a plugin that is not on the printer, if it is installed there
    const twinOf = p => !p.installed && Object.hasOwn(TWINS, p.id)
        ? (sbcData?.plugins || []).find(x => x.id === TWINS[p.id] && x.installed) : undefined;
    // the other way round: the version on the printer of a plugin that is not on the SBC
    const socTwinOf = p => p.installed ? undefined
        : (report?.plugins || []).find(x => x.installed && Object.hasOwn(TWINS, x.id) && TWINS[x.id] === p.id);
    // the plugins on the SBC, then the ones that can be installed there
    const sbcPlugins = () => [...(sbcData?.plugins || []), ...(sbcData?.available || [])];

    function drawPlugins() {
        const block = document.getElementById("oc-plugins");
        if (!block) return;
        block.replaceChildren(el("h3", "", "SOC Plugins"));

        const bar = el("div", "oc-pl-bar");
        for (const [label, check] of [["↻ Reload", false], ["Check for updates", true]]) {
            const button = el("button", check ? "oc-pl-button primary" : "oc-pl-button", label);
            button.type = "button";
            button.disabled = reportBusy;
            button.addEventListener("click", () => loadReport(check));
            bar.appendChild(button);
        }
        bar.appendChild(el("span", "oc-pl-message", reportMessage));
        block.appendChild(bar);

        // install any plugin by its git URL
        const typing = document.activeElement && document.activeElement.id === "oc-pl-url"
            ? document.activeElement.selectionStart : null;
        const form = el("form", "oc-pl-install");
        const url = el("input", "oc-modal-input");
        url.type = "url";
        url.id = "oc-pl-url";
        url.placeholder = "https://github.com/user/plugin";
        url.required = true;
        url.value = urlDraft;
        url.addEventListener("input", () => { urlDraft = url.value; });
        const go = el("button", "oc-pl-button primary oc-pl-inst", "Install from URL");
        go.type = "submit";
        go.disabled = reportBusy;
        form.append(url, go);
        form.addEventListener("submit", event => {
            event.preventDefault();
            const value = url.value.trim();
            if (!/^https:\/\/[A-Za-z0-9.-]+\/[A-Za-z0-9._~\/-]+$/.test(value)) {
                window.alert("Use a git URL like https://github.com/user/plugin");
                return;
            }
            runJob("Install plugin", `oc-plugin install ${value}`, { action: "install-url", url: value })
                .then(started => { if (started) urlDraft = ""; });
        });
        block.appendChild(form);
        if (typing !== null) { url.focus(); url.setSelectionRange(typing, typing); }
        if (!report) return;

        const tiles = el("div", "oc-pl-tiles");
        for (const [key, label, test] of FILTERS) {
            const tile = el("button", key === reportFilter ? "oc-pl-tile active" : "oc-pl-tile");
            tile.type = "button";
            const count = key === "upd" && !report.checked
                ? "?" : report.plugins.filter(test).length;
            tile.appendChild(el("strong", "", String(count)));
            tile.appendChild(el("small", "", label));
            tile.addEventListener("click", () => {
                reportFilter = key;
                drawPlugins();
            });
            tiles.appendChild(tile);
        }
        block.appendChild(tiles);

        const grid = el("div", "oc-pl-grid");
        const test = FILTERS.find(item => item[0] === reportFilter)[2];
        for (const plugin of essentialFirst(report.plugins.filter(test))) {
            const essential = ESSENTIAL.includes(plugin.id);
            const card = el("article", "oc-pl-card" + (essential ? " oc-pl-key" : ""));
            const twin = twinOf(plugin);
            const badges = el("div", "oc-pl-badges");
            const badge = (text, color) =>
                badges.appendChild(el("span", `oc-pl-badge ${color}`, text));
            if (!plugin.installed) {
                if (twin) badge(`Installed on the SBC as: ${twin.name || twin.id}`, "green");
                else badge("Not installed", "blue");
                sourceBadge(plugin, badge);
                if (plugin.compatible === false)
                    badge(`Only ${(plugin.modes || "").replace(/"/g, "").replace(/sbc/, "tunneled")}`, "gray");
            } else {
                badge(plugin.state, plugin.state === "BROKEN" ? "red"
                    : plugin.state === "enabled" ? "green" : "gray");
                sourceBadge(plugin, badge);
                if (!plugin.catalog) badge("Not in catalog", "orange");
                if (plugin.otherOrigin) badge("Different origin", "orange");
                if (plugin.update === "ok") badge("Up to date", "green");
                if (plugin.update === "update") badge("Update available", "orange");
                if (plugin.update === "ahead") badge("Local ahead", "blue");
                if (plugin.update === "unknown") badge("Cannot check", "gray");
                if (plugin.dirty) badge("Modified locally", "red");
                for (const sv of plugin.services || []) {
                    const label = { running: "Running", crashing: "Crashing", stopped: "Stopped", disabled: "Disabled" }[sv.state] || sv.state;
                    const b = badge((plugin.services.length > 1 ? sv.name + ": " : "") + label,
                        sv.state === "running" ? "green" : sv.state === "disabled" ? "gray" : "red");
                    if (sv.detail) b.title = sv.detail;
                }
            }
            card.appendChild(el("h4", "", plugin.name));
            card.appendChild(badges);
            card.appendChild(el("p", "", plugin.description || ""));
            card.appendChild(el("small", "", plugin.installed
                ? [plugin.id, `v${plugin.version}`, plugin.commit].filter(Boolean).join(" · ")
                : plugin.id));
            if (authorOf(plugin)) card.appendChild(el("small", "", `By ${authorOf(plugin)}`));
            card.appendChild(el("small", "", plugin.url || "Local only"));
            if (plugin.installed) {
                ramLines(card, plugin);
                for (const sv of plugin.services || []) if (sv.state === "crashing" && sv.detail)
                    card.appendChild(el("p", "oc-pl-warning", `${sv.name}: ${sv.detail}`));
            }
            const actions = el("div", "oc-pl-actions");
            const link = byIp(plugin.open_link || (twin && twin.open_link));
            if (/^https?:\/\//i.test(link)) {
                const open = el("a", "oc-pl-button primary oc-pl-open", "Open");
                open.href = link;
                open.target = "_blank";
                open.rel = "noopener noreferrer";
                actions.appendChild(open);
            }
            const add = (label, cls, title, question, body) => {
                const b = el("button", cls, label);
                b.type = "button";
                b.disabled = reportBusy;
                b.addEventListener("click", () => runJob(title, question, body));
                actions.appendChild(b);
            };
            if (!plugin.installed && plugin.note) card.appendChild(el("p", "oc-pl-note", plugin.note));
            if (!plugin.installed) {
                if (plugin.compatible !== false && !twin) add("Install", "oc-pl-button primary oc-pl-inst", `Install ${plugin.name}`, `oc-plugin install ${plugin.own ? plugin.url : plugin.id}`,
                    { action: "install", id: plugin.id });
            } else {
                if (plugin.update === "update")
                    add("Update", "oc-pl-button primary", `Update ${plugin.name}`, `oc-plugin update ${plugin.id}`,
                        { action: "update", id: plugin.id });
                if (plugin.dirty)
                    add("Force Update", "oc-pl-button danger", `Force update ${plugin.name}`,
                        `Discards the local changes to the tracked files of ${plugin.id}, then oc-plugin update. Untracked files (settings, data) are kept.`,
                        { action: "force-update", id: plugin.id });
                const remove = el("button", "oc-pl-button danger", "Remove");
                remove.type = "button";
                remove.disabled = reportBusy;
                remove.addEventListener("click", async () => {
                    const action = await askRemove(plugin.name, "");
                    if (action) runJob(`Remove ${plugin.name}`, `oc-plugin remove ${plugin.id}` +
                        (action === "remove" ? " (settings and data kept)" : ", with its settings and data"), { action, id: plugin.id });
                });
                if (!essential) actions.appendChild(remove);
            }
            if (actions.childNodes.length) card.appendChild(actions);
            grid.appendChild(card);
        }
        block.appendChild(grid);
    }

    function fmtRam(kb) {
        if (kb == null || !isFinite(kb)) return "";
        return kb >= 1024 ? `${(kb / 1024).toFixed(1)} MB` : `${kb} kB`;
    }

    async function loadReport(check) {
        if (reportBusy) return;
        reportBusy = true;
        reportMessage = check ? "Checking repositories…" : "Loading…";
        drawPlugins();
        try {
            const response = await fetch(
                REPORT_API + (check ? "?check=1" : ""), { cache: "no-store" }
            );
            const data = await response.json();
            if (!response.ok) throw new Error(data.error || `HTTP ${response.status}`);
            // the report has no author for what is installed: the plain list has it
            try {
                const list = await (await fetch(PLUGINS_API, { cache: "no-store" })).json();
                const authors = new Map((list.plugins || []).map(p => [p.id, p.author]));
                for (const p of data.plugins) p.author = p.author || authors.get(p.id) || "";
            } catch (_) { /* the owner of the repository is shown */ }
            report = data;
            reportMessage = data.catalogOk ? "" : "Catalog not readable";
        } catch (error) {
            reportMessage = `Error: ${error.message}`;
        }
        reportBusy = false;
        drawPlugins();
        drawSbc();           // which ones are on the printer
    }

    // ---- plugin jobs: oc-plugin runs in a terminal on the Creator, its questions are answered here ----
    function modal(title) {
        const back = el("div", "oc-modal");
        const box = el("div", "oc-modal-box");
        box.appendChild(el("strong", "", title));
        back.appendChild(box);
        document.body.appendChild(back);
        return { back, box };
    }

    // Remove: keeps the plugin's saved data unless told otherwise. Resolves "remove", "remove-all" or null.
    function askRemove(name, text) {
        return new Promise(resolve => {
            const { back, box } = modal(`Remove ${name}?`);
            if (text) box.appendChild(el("p", "", text));
            const line = el("label", "oc-term-hide");
            const all = el("input");
            all.type = "checkbox";
            line.append(all, document.createTextNode(" also delete its saved settings and data"));
            box.appendChild(line);
            const actions = el("div", "oc-pl-actions");
            const add = (label, cls, value) => {
                const node = el("button", cls, label);
                node.type = "button";
                node.addEventListener("click", () => { back.remove(); resolve(value()); });
                actions.appendChild(node);
            };
            add("Remove", "oc-pl-button danger", () => all.checked ? "remove-all" : "remove");
            add("Cancel", "oc-pl-button", () => null);
            box.appendChild(actions);
        });
    }

    async function postJob(path, body) {
        const response = await fetch(JOB_API + path, {
            method: "POST",
            headers: { "X-OC-Update": "1", "Content-Type": "application/json" },
            body: JSON.stringify(body)
        });
        return response.json();
    }

    const SELF_HELP = "If it asks questions (SBC user, port, password), answer them over SSH on the Creator:\n  printf 'answer\\n' > /tmp/oc-api-plugin-job/input\n(an empty answer accepts the [default]).";

    // User (the suggested one between brackets, unless another is typed) and password.
    // Resolves with { user, password }, or null if cancelled.
    function askLogin(title, text, where, suggested, error) {
        return new Promise(resolve => {
            const { back, box } = modal(title);
            const form = el("form", "oc-command-form");
            const lines = el("p", "", text);
            lines.style.whiteSpace = "pre-wrap";
            form.appendChild(lines);
            if (error) form.appendChild(el("p", "oc-bad", error));
            form.appendChild(el("small", "", where));
            const field = (label, type, hint, complete) => {
                const line = el("label", "oc-login-field", label);
                const input = el("input", "oc-modal-input");
                input.type = type;
                input.placeholder = hint;
                input.autocomplete = complete;
                line.appendChild(input);
                form.appendChild(line);
                return input;
            };
            const user = field(`User [${suggested}]`, "text", suggested, "off");
            user.spellcheck = false;
            user.autocapitalize = "none";
            const password = field("Password", "password", "", "current-password");
            password.required = true;
            const close = value => { back.remove(); resolve(value); };
            const actions = el("div", "oc-pl-actions");
            const ok = el("button", "oc-pl-button primary", "Confirm");
            ok.type = "submit";
            const cancel = el("button", "oc-pl-button", "Cancel");
            cancel.type = "button";
            cancel.addEventListener("click", () => close(null));
            actions.append(ok, cancel);
            form.appendChild(actions);
            form.addEventListener("submit", event => {
                event.preventDefault();
                close({ user: user.value.trim() || suggested, password: password.value });
            });
            box.appendChild(form);
            password.focus();
        });
    }

    // Plugins are installed and removed only with the Creator's SSH account; updates just ask to confirm.
    let socUser = "opencreator";
    // Asks the login until it is right (or cancelled: null), then returns the server's answer.
    async function postWithLogin(title, text, action, post) {
        const updating = action === "update" || action === "force-update";
        if (updating && !window.confirm(text)) return null;
        let error = "", force = {};
        for (;;) {
            const login = updating ? {} : await askLogin(title, text, "SSH account of the Creator (SOC). It is not stored.", socUser, error);
            if (!login) return null;
            if (login.user) socUser = login.user;       // suggested again next time
            let result = await post({ ...login, ...force });
            if (result.need_force) {
                if (!window.confirm("The print state cannot be read.\nAre you sure the printer is not printing?")) return null;
                force = { force: "1" };
                result = await post({ ...login, ...force });
            }
            if (updating || !result.need_login) return result;
            error = result.error;
        }
    }

    // true if the job was started
    async function runJob(title, question, body) {
        const self = body.id === "api-server";
        const warning = self ? `\n\nThis updates the API Server itself: it stops until the update ends, so this page cannot pass on your answers. ${SELF_HELP}` : "";
        if (jobOpen) return false;
        try {
            const result = await postWithLogin(title, question + warning, body.action, extra => postJob("", { ...body, ...extra }));
            if (!result) return false;
            if (!result.success && /still running/.test(result.error || "")) {
                // e.g. its window was closed while it waited for an answer: show it again
                showJob("Running job");
                return false;
            }
            if (!result.success) throw new Error(result.error || "Failed");
            showJob(title);
            return true;
        } catch (error) {
            window.alert(error.message);
            return false;
        }
    }

    // terminal output: no carriage returns or colour codes
    const cleanTerm = text => text
        .replace(/\x1b\[[0-9;?]*[A-Za-z]/g, "")
        .replace(/\x1b\][^\x07]*\x07/g, "")
        .replace(/\r+\n/g, "\n")
        .replace(/[^\n]*\r(?!\n)/g, "");

    function showJob(title, lost, sbcJob) {
        jobOpen = true;
        const { back, box } = modal(title);
        box.classList.add("oc-term-box");
        const status = el("p", "", "Running…");
        const output = el("pre", "oc-term", "");
        const form = el("form", "oc-term-input");
        const input = el("input", "oc-modal-input");
        input.type = "text";
        input.placeholder = "answer, then Enter (an empty Enter accepts the [default])";
        input.autocomplete = "off";
        const hide = el("label", "oc-term-hide");
        const hideBox = el("input");
        hideBox.type = "checkbox";
        hideBox.addEventListener("change", () => { input.type = hideBox.checked ? "password" : "text"; input.focus(); });
        hide.append(hideBox, document.createTextNode(" hide (password)"));
        const send = el("button", "oc-pl-button primary", "Send");
        send.type = "submit";
        const ctrlc = el("button", "oc-pl-button danger", "Ctrl+C");
        ctrlc.type = "button";
        ctrlc.addEventListener("click", () => sendInput("\x03"));
        form.append(input, hide, send, ctrlc);
        let closed = false, running = true;
        const closeBtn = el("button", "oc-pl-button", "Close");
        closeBtn.type = "button";
        closeBtn.addEventListener("click", () => {
            if (running && !window.confirm(`The job is still running on the ${sbcJob ? "SBC" : "Creator"}.\nClose this window anyway? (it keeps running)`)) return;
            closed = true;
            jobOpen = false;
            back.remove();
            if (sbcJob) loadSbc(false);
            else loadReport(false).then(() => { if (!sbcSeen) loadSbc(false); });
        });
        box.append(status, output, form, closeBtn);

        async function sendInput(text) {
            try {
                const result = !sbcJob ? await postJob("/input", { text })
                    : await (await fetch(`${SBC_API}/job-input`, {
                        method: "POST",
                        headers: { "X-OC-Update": "1", "Content-Type": "application/json" },
                        body: JSON.stringify({ job: sbcJob, text })
                    })).json();
                if (!result.success) status.textContent = result.error;
            } catch (error) {
                status.textContent = "Cannot send: " + error.message;
            }
        }
        form.addEventListener("submit", event => {
            event.preventDefault();
            const text = input.value;
            input.value = "";
            sendInput(text);      // a hidden password is not echoed by the terminal either
            input.focus();
        });
        input.focus();

        const deadline = Date.now() + 30 * 60000;
        const poll = async () => {
            if (closed) return;
            try {
                const response = await fetch(sbcJob ? `${SBC_API}/job-status?job=${encodeURIComponent(sbcJob)}` : JOB_API, { cache: "no-store" });
                const result = await response.json();
                if (sbcJob && !result.success) throw new Error(result.error);     // the monitor is restarting
                const atBottom = output.scrollHeight - output.scrollTop - output.clientHeight < 40;
                output.textContent = cleanTerm(result.log || "");
                if (atBottom) output.scrollTop = output.scrollHeight;
                const last = output.textContent.split("\n").pop();
                if (/password|passphrase/i.test(last) && !hideBox.checked) { hideBox.checked = true; input.type = "password"; }
                if (!result.running) {
                    running = false;
                    form.remove();
                    status.textContent = result.exit_code === 0 ? "Completed." : `Failed (exit code ${result.exit_code ?? "unknown"}).`;
                    status.className = result.exit_code === 0 ? "oc-good" : "oc-bad";
                    return;
                }
                status.textContent = /[:?\]]\s*$/.test(last) ? "Waiting for your answer…" : "Running…";
            } catch (_) {
                // updating the API Server stops it: the job keeps running, keep asking
                status.textContent = sbcJob ? "Waiting for the SBC…" : lost || "The API Server is restarting (its own update). " +
                    "If the update asks something, answer over SSH: printf 'answer\\n' > /tmp/oc-api-plugin-job/input";
            }
            if (Date.now() < deadline) window.setTimeout(poll, 1000);
        };
        poll();
    }

    // ---- SBC Plugins: the ones on the SBC, through its Mode Monitor (this API Server passes the requests on) ----
    const isUpToDate = p => p.installed && p.remote_reachable && !p.dirty && !(p.updates_available > 0);
    const SBC_FILTERS = [
        ["all", "All", () => true],
        ["ok", "Up to date", isUpToDate],
        ["upd", "To update", p => p.updates_available > 0 || (!p.installed && p.kind === "manager")],
        ["avail", "Available", p => !p.installed && p.kind !== "manager" && !socTwinOf(p)],
        ["dirty", "Local changes", p => p.dirty],
        ["off", "Unreachable", p => p.installed && !p.no_repo && p.remote_reachable === false],
        ["down", "Stopped", p => (p.services || []).some(x => x.state !== "running")]
    ];
    let sbcData = null;
    let sbcFilter = "all";
    // The plugins the others stand on, on the two machines: first in the lists, in this order (after the plugin manager), framed
    // in blue, updated like the others, no Remove button. The others keep the order they come in, by name.
    const ESSENTIAL = ["api-server", "oc-tunneled-mode-monitor"];
    const place = p => p.kind === "manager" ? -1 : ESSENTIAL.includes(p.id) ? ESSENTIAL.indexOf(p.id) : ESSENTIAL.length;
    const essentialFirst = list => [...list].sort((a, b) => place(a) - place(b));

    let sbcBusy = false;
    let sbcMessage = "";
    let sbcSeen = false;        // it has answered since this page was opened: from then on it is there, also while it restarts
    let sbcDraft = "";
    let sbcTried = false;
    let sbcClass = "";

    function sbcCard(p) {
        const card = el("article", "oc-pl-card" + (p.highlight || ESSENTIAL.includes(p.id) ? " oc-pl-key" : ""));
        card.appendChild(el("h4", "", p.name || p.id));

        const badges = el("div", "oc-pl-badges");
        const badge = (text, color) => badges.appendChild(el("span", `oc-pl-badge ${color}`, text));
        const socTwin = socTwinOf(p);
        if (socTwin) badge(`Installed on the printer as: ${socTwin.name || socTwin.id}`, "green");
        else if (!p.installed) badge("Not installed", p.kind === "manager" ? "orange" : "blue");
        else if (p.no_repo) badge("No GitHub repo", "gray");
        else if (p.remote_reachable === null || p.remote_reachable === undefined) badge("Not checked", "gray");
        else if (!p.remote_reachable) badge("GitHub unavailable", "red");
        else if (p.updates_available > 0) badge(p.git ? `${p.updates_available} update(s)` : `Update: ${p.remote_version}`, "orange");
        else if (p.updates_available === null) badge("Installed", "green");
        else badge("Up to date", "green");
        if (p.local_ahead > 0) badge(`${p.local_ahead} local commit(s)`, "blue");
        for (const sv of p.services || []) {
            const label = { running: "Running", crashing: "Crashing", stopped: "Stopped", disabled: "Disabled" }[sv.state] || sv.state;
            const b = badges.appendChild(el("span", `oc-pl-badge ${sv.state === "running" ? "green" : sv.state === "disabled" ? "gray" : "red"}`,
                (p.services.length > 1 ? sv.name + ": " : "") + label));
            if (sv.detail) b.title = sv.detail;
        }
        if (p.dirty) badge("Local changes", "red");
        sourceBadge(p, badge);
        card.appendChild(badges);

        card.appendChild(el("p", "", p.description || ""));
        card.appendChild(el("small", "", [
            authorOf(p) && `By ${authorOf(p)}`,
            p.version && `v${p.version}`,
            p.branch,
            p.git && `Local ${(p.local_commit || "?").slice(0, 7)}`,
            p.git && `GitHub ${(p.remote_commit || "?").slice(0, 7)}`,
            p.installed && !p.git && p.kind === "plugin" && "not a git checkout"
        ].filter(Boolean).join(" · ")));
        if (p.ramKb != null) {
            ramLines(card, p);
        }
        const repo = (p.repository || "").replace(/\.git$/, "");
        if (/^https:\/\/github\.com\/[^/]+\/[^/]+\/?$/.test(repo)) {
            const link = el("a", "oc-project-link", repo);
            link.href = repo;
            link.target = "_blank";
            link.rel = "noopener noreferrer";
            card.appendChild(link);
        }
        if (!p.installed && p.note) card.appendChild(el("p", "oc-pl-note", p.note));
        if (p.error && p.installed) card.appendChild(el("p", "oc-project-warning", `GitHub: ${p.error}`));
        for (const sv of p.services || []) if (sv.state === "crashing" && sv.detail)
            card.appendChild(el("p", "oc-project-warning", `${sv.name}: ${sv.detail}`));

        const actions = el("div", "oc-pl-actions");
        if (/^https?:\/\//i.test(p.open_link || "")) {
            const open = el("a", "oc-pl-button primary oc-pl-open", "Open");
            open.href = byIp(p.open_link);
            open.target = "_blank";
            open.rel = "noopener noreferrer";
            actions.appendChild(open);
        }
        addSwitches(p, actions);
        const add = (label, cls, action) => {
            const node = el("button", cls, label);
            node.type = "button";
            node.addEventListener("click", action);
            node.disabled = sbcBusy;
            actions.appendChild(node);
        };
        if (p.kind === "manager") {
            if (p.official) {
                // OpenCreator's own: opencreator-updater updates it
            } else if (!p.installed) {
                add("Install", "oc-pl-button primary oc-pl-inst", () => runSbc(`Install ${p.name}`,
                    `Clone ${p.repository} into ~/oc-plugin-manager-for-SBC and run its install.sh (it uses sudo).`, "pm-install"));
            } else {
                if (p.updates_available > 0) add("Update", "oc-pl-button primary", () => runSbc(`Update ${p.name}`,
                    "git pull, then install.sh again (it also downloads the latest oc_plugin.py).", "pm-update"));
                add(p.git ? "Reinstall" : "Install from GitHub", "oc-pl-button", () => runSbc(`Reinstall ${p.name}`,
                    "Run install.sh again: downloads the latest oc_plugin.py and refreshes the boot service. Installed plugins are kept.", "pm-update"));
            }
        } else if (!p.installed) {
            if (!socTwin && sbcData?.oc_plugin) add("Install", "oc-pl-button primary oc-pl-inst", () => runSbc(`Install ${p.name}`,
                `oc-plugin install ${p.repository}`, "install-url", { url: p.repository }));
        } else if (sbcData?.oc_plugin) {
            if (p.updates_available > 0) add("Update", "oc-pl-button primary", () => runSbc(`Update ${p.name}`,
                `oc-plugin update ${p.id}`, "update/" + encodeURIComponent(p.id)));
            if (p.git && p.dirty)
                add("Force Update", "oc-pl-button danger", () => runSbc(`Force update ${p.name}`,
                    `Discards the local changes to the tracked files of ${p.id}, then oc-plugin update. Untracked files (settings, data) are kept.`,
                    "force-update/" + encodeURIComponent(p.id)));
            if (!ESSENTIAL.includes(p.id)) add("Remove", "oc-pl-button danger", async () => {
                const action = await askRemove(p.name, "");
                if (action) runSbc(`Remove ${p.name}`, `oc-plugin remove ${p.id}` +
                    (action === "remove" ? " (settings and data kept)" : ", with its settings and data"),
                    `${action}/${encodeURIComponent(p.id)}`);
            });
        }
        card.appendChild(actions);
        return card;
    }

    async function loadSbc(check) {
        if (sbcBusy) return;
        sbcBusy = true;
        sbcMessage = check ? "Checking repositories…" : "Loading…";
        drawSbc();
        try {
            const response = await fetch(SBC_API + (check ? "?refresh=1" : ""), { cache: "no-store" });
            const data = await response.json();
            if (!response.ok || !Array.isArray(data.plugins)) throw new Error(data.error || `HTTP ${response.status}`);
            sbcData = data;
            sbcSeen = true;
            sbcMessage = "";
        } catch (error) {
            sbcData = null;
            sbcMessage = `The SBC does not answer: it is off, not connected, or without the Mode Monitor (${error.message}).`;
        }
        sbcBusy = false;
        sbcTried = true;
        drawSbc();
        drawPlugins();       // which ones are on the SBC
        drawPluginLinks();
    }

    // Everything on the SBC asks its login, updates too: they use sudo there.
    async function runSbc(title, question, path, body = {}) {
        if (jobOpen) return false;
        const post = async login => {
            const send = async force => (await fetch(`${SBC_API}/${path}${force ? "?force=1" : ""}`, {
                method: "POST",
                headers: { "X-OC-Update": "1", "Content-Type": "application/json" },
                body: JSON.stringify({ ...body, ...login })
            })).json();
            const result = await send(false);
            if (!result.need_force) return result;
            return window.confirm("The print state cannot be read.\nAre you sure the printer is not printing?") ? send(true) : null;
        };
        try {
            let error = "";
            for (;;) {
                const login = await askLogin(title, question, "Account of the SBC the Mode Monitor runs as (sudo). It is not stored.",
                    sbcData?.user || "pi", error);
                if (!login) return false;
                const result = await post(login);
                if (!result) return false;
                if (result.success) {
                    showJob(title, null, result.job);
                    return true;
                }
                if (!/password|user /i.test(result.error || "")) throw new Error(result.error || "Failed");
                error = result.error;
            }
        } catch (error) {
            window.alert(error.message);
            return false;
        }
    }

    function drawSbc() {
        const block = document.getElementById("oc-sbc-plugins");
        if (!block) return;
        // no SBC answers: no section, only the way to add one. It comes back by itself when it answers.
        if (!sbcSeen) {
            block.replaceChildren();
            block.className = "oc-no-sbc";
            if (sbcBusy && !sbcTried) return;
            const add = el("button", "oc-pl-button primary", "+ Add SBC");
            add.type = "button";
            add.addEventListener("click", () => runJob("Add SBC",
                "Any computer with Linux (Debian, Ubuntu, Raspberry Pi OS, Armbian, Mint): a Raspberry, an Orange Pi, a mini PC, an old notebook. " +
                "It must be on, on the same network, with SSH on.\n\n" +
                "Its IP address, user and password are asked once, in the next window. Then the two are linked and nothing is asked any more.\n\n" +
                "Without Klipper it runs the plugins for the printer in SoC mode. With Klipper (opencreator-tunnel) and the USB cable, tunneled mode too.",
                { action: "add-sbc" }));
            block.append(add, el("small", "", "No SBC found. If there is one, check that it is on and connected."));
            return;
        }
        block.className = sbcClass;
        block.replaceChildren(el("h3", "", "SBC Plugins"));

        const bar = el("div", "oc-pl-bar");
        for (const [label, check] of [["↻ Reload", false], ["Check for updates", true]]) {
            const button = el("button", check ? "oc-pl-button primary" : "oc-pl-button", label);
            button.type = "button";
            button.disabled = sbcBusy || (check && !sbcData);
            button.addEventListener("click", () => loadSbc(check));
            bar.appendChild(button);
        }
        bar.appendChild(el("span", "oc-pl-message", sbcMessage));
        block.appendChild(bar);
        if (!sbcData) return;

        const form = el("form", "oc-pl-install");
        const url = el("input", "oc-modal-input");
        url.type = "url";
        url.id = "oc-sbc-url";
        url.placeholder = "https://github.com/user/plugin";
        url.required = true;
        url.value = sbcDraft;
        url.addEventListener("input", () => { sbcDraft = url.value; });
        const go = el("button", "oc-pl-button primary oc-pl-inst", "Install from URL");
        go.type = "submit";
        go.disabled = sbcBusy || !sbcData.oc_plugin;
        form.append(url, go);
        form.addEventListener("submit", event => {
            event.preventDefault();
            const value = url.value.trim();
            if (!/^https:\/\/[A-Za-z0-9.-]+\/[A-Za-z0-9._~\/-]+$/.test(value)) {
                window.alert("Use a git URL like https://github.com/user/plugin");
                return;
            }
            runSbc("Install plugin on the SBC", `oc-plugin install ${value}`, "install-url", { url: value })
                .then(started => { if (started) sbcDraft = ""; });
        });
        block.appendChild(form);

        const tiles = el("div", "oc-pl-tiles");
        for (const [key, label, test] of SBC_FILTERS) {
            const tile = el("button", key === sbcFilter ? "oc-pl-tile active" : "oc-pl-tile");
            tile.type = "button";
            tile.append(el("strong", "", String(sbcPlugins().filter(test).length)), el("small", "", label));
            tile.addEventListener("click", () => { sbcFilter = key; drawSbc(); });
            tiles.appendChild(tile);
        }
        block.appendChild(tiles);
        const grid = el("div", "oc-pl-grid");
        const test = SBC_FILTERS.find(item => item[0] === sbcFilter)[2];
        essentialFirst(sbcPlugins().filter(test)).forEach(p => grid.appendChild(sbcCard(p)));
        block.appendChild(grid);
    }

    function renderPlugins(parent) {
        const sbcBlock = section(parent, "SBC Plugins");
        sbcBlock.id = "oc-sbc-plugins";
        sbcClass = sbcBlock.className;
        section(parent, "SOC Plugins").id = "oc-plugins";
        drawSbc();
        drawPlugins();
        if (!sbcData) loadSbc(false);
        if (!report) loadReport(false);
    }

    // ---- OpenCreator's commands (startup/commands on the Creator) ----
    let commands = null;         // null: not loaded yet
    let commandsMode = "";

    async function loadCommands(mode) {
        commandsMode = mode;
        try {
            const response = await fetch(COMMANDS_API, { cache: "no-store" });
            commands = response.ok ? (await response.json()).commands || [] : [];
        } catch (_) {
            commands = [];
            commandsMode = "";   // asked again at the next refresh
        }
        const block = document.getElementById("oc-commands");
        if (block) drawCommands(block);
    }

    function drawCommands(block) {
        const shown = (commands || []).filter(command => command.available);
        block.replaceChildren();
        if (!shown.length) return;
        block.appendChild(el("h4", "", "OpenCreator commands"));
        const actions = el("div", "oc-control-actions");
        for (const command of shown) {
            const node = el("button", "oc-control-button", command.title);
            node.type = "button";
            node.disabled = !command.enabled;
            node.title = command.description || command.name;
            node.addEventListener("click", () => askCommand(command));
            actions.appendChild(node);
        }
        block.appendChild(actions);
        const off = shown.filter(command => !command.enabled).map(command => `"${command.name}"`);
        if (off.length) block.appendChild(el("p", "oc-commands-note",
            `New commands are off. To allow them, in api-server.json on the Creator: "enabled_commands": [${off.join(", ")}]`));
    }

    function renderCommands(parent, mode) {
        const block = el("div", "oc-commands");
        block.id = "oc-commands";
        parent.appendChild(block);
        drawCommands(block);
        if (commands === null || commandsMode !== mode) loadCommands(mode);
    }

    // What it does, its parameters, Run or Cancel.
    function askCommand(command) {
        const { back, box } = modal(command.title);
        const form = el("form", "oc-command-form");
        if (command.description) form.appendChild(el("p", "", command.description));
        form.appendChild(el("small", "", command.name + (command.usage ? ` - usage: ${command.usage}` : "")));
        let select = null, input = null;
        if (command.params.length) {
            select = el("select", "oc-modal-input");
            for (const param of command.params) {
                const option = el("option", "", param.label);
                option.value = param.value;
                select.appendChild(option);
            }
            if (command.free) {
                const option = el("option", "", "Other…");
                option.value = "\u0000";
                select.appendChild(option);
            }
            form.appendChild(select);
        }
        if (command.free) {
            input = el("input", "oc-modal-input");
            input.type = "text";
            input.maxLength = 190;
            input.placeholder = command.free;
            input.autocomplete = "off";
            // choices of a usage line such as: name [on | off]
            const words = [...new Set((command.usage.match(/\[[^\]]*\|[^\]]*\]/g) || [])
                .flatMap(part => part.slice(1, -1).split("|")).map(word => word.replace(/[[\]]/g, "").trim())
                .filter(word => /^[\w.:=+-]+$/.test(word)))];
            if (words.length) {
                const list = el("datalist");
                list.id = "oc-command-words";
                for (const word of words) list.appendChild(el("option", "", word));
                input.setAttribute("list", list.id);
                form.appendChild(list);
            }
            form.appendChild(input);
            if (select) {
                const other = () => { input.hidden = select.value !== "\u0000"; };
                select.addEventListener("change", other);
                other();
            }
        }
        const buttons = el("div", "oc-pl-actions");
        const cancel = el("button", "oc-pl-button", "Cancel");
        cancel.type = "button";
        cancel.addEventListener("click", () => back.remove());
        const run = el("button", "oc-pl-button primary", "Run");
        run.type = "submit";
        buttons.append(run, cancel);
        form.appendChild(buttons);
        form.addEventListener("submit", async event => {
            event.preventDefault();
            const chosen = select && select.value !== "\u0000"
                ? command.params.find(param => param.value === select.value) : null;
            const args = (chosen ? chosen.value : input ? input.value : "").trim();
            const danger = (chosen && chosen.danger) || command.params.some(param => param.danger && args.split(/\s+/).includes(param.value));
            if (danger && !window.confirm(`${command.title} ${args}\n\nThis cannot be undone. Are you sure?`)) return;
            back.remove();
            await runCommand(command, args);
        });
        box.appendChild(form);
        (input && !input.hidden ? input : run).focus();
    }

    async function runCommand(command, args) {
        const post = async body => {
            const response = await fetch(`${COMMANDS_API}/run`, {
                method: "POST",
                headers: { "X-OC-Update": "1", "Content-Type": "application/json" },
                body: JSON.stringify(body)
            });
            return response.json();
        };
        try {
            let result = await post({ name: command.name, args });
            if (result.need_force) {
                if (!window.confirm("The print state cannot be read.\nAre you sure the printer is not printing?")) return;
                result = await post({ name: command.name, args, force: "1" });
            }
            if (!result.success && /still running/.test(result.error || "")) {
                showJob("Running job");
                return;
            }
            if (!result.success) throw new Error(result.error || "Failed");
            showJob(command.title, "No answer from the Creator: trying again…");
        } catch (error) {
            window.alert(`${command.title}: ${error.message}`);
        }
    }

    const askScreen = what => fetch("/api/cmd/oc-screen", { method: "POST", cache: "no-store", headers: { "X-OC-Update": "1" }, body: what });

    // 256 MB only. The printer does it by itself, switching to another screen first: here it is only followed
    let removingHelix = false;
    function helixButton(on) {
        const button = el("button", "oc-control-button oc-remove-helix", removingHelix ? "Uninstalling Helix…" : "Uninstall Helix to free RAM");
        button.type = "button";
        button.title = "This printer has 256 MB of memory: HelixScreen is not recommended on it";
        button.disabled = removingHelix;
        button.addEventListener("click", async () => {
            if (!window.confirm("Uninstall HelixScreen from the printer?" + (on ? "\nThe screen switches to HappyScreen first." : ""))) return;
            removingHelix = true;
            button.disabled = true;
            button.textContent = "Uninstalling Helix…";
            try {
                let response = await askScreen("remove-helix");
                let result = await response.json();
                if (!response.ok || !result.success) throw new Error(result.error || result.stderr || `HTTP ${response.status}`);
                for (let i = 0; i < 80; i++) {
                    await new Promise(done => window.setTimeout(done, 3000));
                    response = await askScreen("status");
                    result = await response.json();
                    let now = null;
                    try { now = JSON.parse(result.stdout || result.message); } catch { continue; }
                    if (now.busy) continue;
                    if (/not removed/.test(now.last)) throw new Error(now.last);
                    break;
                }
            } catch (error) {
                window.alert(`HelixScreen not uninstalled: ${error.message}`);
            }
            removingHelix = false;
            await refresh();
        });
        return button;
    }

    function renderControls(parent, data) {
        const controls = section(parent, "Controls");
        const actions = el("div", "oc-control-actions");

        if (data.soc.mode === "tunneled") {
            const goSoc = el("button", "oc-control-button", "Go SoC");
            goSoc.type = "button";
            goSoc.addEventListener("click", () => {
                if (window.confirm("Switch the Creator 5 to SoC mode?")) {
                    window.open("/api/go-soc", "_blank", "noopener");
                }
            });
            actions.appendChild(goSoc);
        }

        const currentScreen = String(data.creator.screen || "").toLowerCase();

        // with 256 MB of memory HelixScreen only if the user has installed it all the same
        for (const screen of data.creator.small_memory && !data.creator.helix ? ["grumpy", "happy"] : ["grumpy", "helix", "happy"]) {
            const label = {
                grumpy: "Switch to Grumpy",
                helix: "Switch to Helix",
                happy: "Switch to Happy"
            }[screen];

            const button = el("button", "oc-control-button", label);
            button.type = "button";
            button.disabled = currentScreen === screen;

            button.addEventListener("click", async () => {
                if (!window.confirm(`Switch the screen to ${screen}?`)) {
                    return;
                }

                button.disabled = true;
                try {
                    const response = await fetch("/api/cmd/oc-screen", {
                        method: "POST",
                        cache: "no-store",
                        headers: { "X-OC-Update": "1" },
                        body: screen
                    });
                    const result = await response.json();

                    if (!response.ok || !result.success) {
                        throw new Error((result.stderr || result.error || "").trim() || `HTTP ${response.status}`);
                    }

                    await refresh();
                    // the switch goes on after the answer
                    for (const wait of [4000, 10000, 20000]) window.setTimeout(refresh, wait);
                } catch (error) {
                    window.alert(`Screen switch failed: ${error.message}`);
                    button.disabled = false;
                }
            });

            actions.appendChild(button);
        }

        // only when it can really be done: the SBC on the USB cable. In tunneled mode there is "Go SoC"
        if (data.soc.mode !== "tunneled" && data.external_host?.usb !== false) {
            const tunneled = el("button", "oc-control-button", "Switch to Tunneled");
            tunneled.type = "button";
            tunneled.disabled =
                data.external_host?.reachable !== true ||
                data.soc.mode === "tunneled";

            tunneled.addEventListener("click", () => {
                if (tunneled.disabled) return;

                if (!window.confirm("Switch the Creator 5 to Tunneled mode?")) {
                    return;
                }

                window.top.location.href = `${window.location.protocol}//${window.location.hostname}:8765/go_tunneled`;
            });

            actions.appendChild(tunneled);
        }
        if (data.creator.small_memory && data.creator.helix) actions.appendChild(helixButton(currentScreen === "helix"));
        controls.appendChild(actions);
        renderCommands(controls, data.soc.mode);
    }


    function parseToolchanges(value) {
        if (typeof value !== "string") return null;
        const result = {};
        for (const line of value.split(/\r?\n/)) {
            const match = line.match(/^\s*(Total|T[0-3])\s*:\s*(\d+)\s*$/i);
            if (match) result[match[1].toUpperCase()] = Number(match[2]);
        }
        return Object.keys(result).length ? result : null;
    }

    function decodeFile(info) {
        if (!info || info.exists !== true || typeof info.data !== "string") return null;
        try {
            const binary = atob(info.data);
            return Uint8Array.from(binary, char => char.charCodeAt(0));
        } catch {
            return null;
        }
    }

    function fileDate(info) {
        if (!Number.isFinite(info?.mtime_ns)) return "Unknown";
        return new Date(info.mtime_ns / 1e6).toLocaleString();
    }

    function calibrationDetails(filename, info) {
        const bytes = decodeFile(info);
        if (!bytes) return "File unavailable";

        const size = `${bytes.length.toLocaleString()} bytes`;

        try {
            let raw = new TextDecoder().decode(bytes);
            raw = raw.replace(/\/\*[\s\S]*?\*\//g, "");
            const data = JSON.parse(raw);

            if (filename === "extruder.json") {
                const number = value =>
                    Number.isFinite(Number(value)) ? Number(value).toFixed(3) : "not set";

                const tools = ["t0", "t1", "t2", "t3"].map(key =>
                    `${key.toUpperCase()}: X ${number(data[key + "_offset_x"])}, Y ${number(data[key + "_offset_y"])}, Z ${number(data[key + "_offset_z"])}`
                );

                return [
                    size,
                    `Focal offset: ${data.focal_offset ?? "not set"}`,
                    `Pixel distance: ${data.pixel_distance ?? "not set"}`,
                    `Current extruder: ${data.now_extruder ?? "not set"}`,
                    ...tools
                ].join(" · ");
            }

            return [
                size,
                ...Object.entries(data).map(([key, value]) => `${key}: ${value}`)
            ].join(" · ");
        } catch {
            return size + " · Unreadable calibration data";
        }
    }


    // Without the SBC on the USB cable there is nothing to compare or to copy: only what the printer counted.
    function renderCounters(parent, data) {
        const block = section(parent, "Counters");
        const creator = data?.creator || data || {};
        const card = (title, values) => {
            const node = el("div", "oc-sync-card");
            node.appendChild(el("h4", "", title));
            if (!values.length) row(node, "Creator 5", "Unavailable", "bad");
            for (const [label, value] of values) row(node, label, value);
            block.appendChild(node);
        };
        const tools = parseToolchanges(creator.toolchanges);
        card("Toolchanges", tools ? ["TOTAL", "T0", "T1", "T2", "T3"].map(key => [key, String(tools[key] ?? "—")]) : []);
        const hours = creator.nozzle_hours || {};
        card("Nozzle Hours", [0, 1, 2, 3].filter(i => Number.isFinite(hours[`nozzle_seconds_t${i}`]))
            .map(i => [`T${i}`, `${(hours[`nozzle_seconds_t${i}`] / 3600).toFixed(2)} h`]));
    }

    function renderSynchronization(parent, data) {
        const block = section(parent, "Data Synchronization");
        const directionRow = el("div", "oc-sync-direction");
        directionRow.appendChild(el(
            "span", "oc-sync-direction-label", "Current direction"
        ));
        directionRow.appendChild(el(
            "span", "oc-sync-direction-value",
            data?.sync_direction || "Unavailable"
        ));
        block.appendChild(directionRow);

        if (!data || data.success === false) {
            row(block, "Synchronization data", data?.error || "Unavailable", "bad");
            return;
        }

        const creator = data.creator || data;
        const external = data.external_host || {};
        const hostAvailable = external.available === true;
        const mode = data.mode;
        const filesA = creator.firmware_res?.files || {};
        const filesB = external.firmware_res?.files || {};

        const card = title => {
            const node = el("div", "oc-sync-card");
            node.appendChild(el("h4", "", title));
            block.appendChild(node);
            return node;
        };

        const status = (node, valid, equal) => {
            const value = !hostAvailable || !valid
                ? ["Unavailable", "bad"]
                : equal ? ["Synced", "good"] : ["Out of sync", "bad"];
            row(node, "Sync status", value[0], value[1], "oc-status-row");
        };

        const addSyncButton = (node, item, valid, equal) => {
            const label = "Sync";
            const canSync = hostAvailable && valid && !equal &&
                (mode === "soc" || mode === "tunneled");

            const button = el("button", "oc-sync-button", label);
            button.type = "button";
            button.disabled = !canSync;

            button.addEventListener("click", async () => {
                button.disabled = true;
                button.textContent = "Syncing…";

                try {
                    const response = await fetch(`${SYNC_API}/${item}`, {
                        method: "POST"
                    });
                    const result = await response.json();

                    if (!response.ok || result.success !== true)
                        throw new Error(result.error || `HTTP ${response.status}`);

                    await refresh();
                } catch (error) {
                    window.alert(`Synchronization failed: ${error.message}`);
                    button.disabled = !canSync;
                    button.textContent = label;
                }
            });

            node.appendChild(button);
        };

        const toolchanges = value => {
            const parsed = parseToolchanges(value || "");
            return parsed
                ? ["TOTAL", "T0", "T1", "T2", "T3"]
                    .map(key => `${key}: ${parsed[key] ?? "—"}`).join(" · ")
                : "Unavailable";
        };

        const aTools = parseToolchanges(creator.toolchanges || "");
        const bTools = parseToolchanges(external.toolchanges || "");

        const toolsCard = card("Toolchanges");
        // One value at a time: External Host, then Creator 5, so a
        // difference is easy to see; differing pairs are highlighted.
        for (const key of ["TOTAL", "T0", "T1", "T2", "T3"]) {
            const diff = hostAvailable && bTools && aTools &&
                String(bTools[key]) !== String(aTools[key]);
            row(toolsCard, `${key} · External Host`,
                hostAvailable && bTools ? String(bTools[key] ?? "—") : "Unavailable",
                hostAvailable && bTools ? (diff ? "warning" : "good") : "bad", "oc-nozzle-hours-row");
            row(toolsCard, `${key} · Creator 5`,
                aTools ? String(aTools[key] ?? "—") : "Unavailable",
                aTools ? (diff ? "warning" : "good") : "bad", "oc-nozzle-hours-row");
        }
        const toolsValid = !!aTools && !!bTools;
        const toolsEqual = toolsValid &&
            JSON.stringify(aTools) === JSON.stringify(bTools);
        status(toolsCard, toolsValid, toolsEqual);
        addSyncButton(toolsCard, "toolchanges", toolsValid, toolsEqual);

        const hoursCard = card("Nozzle Hours");
        const aHours = creator.nozzle_hours || {};
        const bHours = external.nozzle_hours || {};
        const hourKeys = Array.from({length: 4}, (_, i) => `nozzle_seconds_t${i}`);
        let hoursValid = true;
        let hoursEqual = true;

        for (let i = 0; i < 4; i++) {
            const key = `nozzle_seconds_t${i}`;
            const a = aHours[key];
            const b = bHours[key];
            const valid = Number.isFinite(a) && Number.isFinite(b);
            hoursValid = hoursValid && valid;
            hoursEqual = hoursEqual && valid && a === b;

            const diff = valid && hostAvailable && a !== b;
            row(hoursCard, `T${i} · External Host`,
                hostAvailable && Number.isFinite(b) ? `${(b / 3600).toFixed(2)} h` : "Unavailable",
                hostAvailable && Number.isFinite(b) ? (diff ? "warning" : "good") : "bad", "oc-nozzle-hours-row");
            row(hoursCard, `T${i} · Creator 5`,
                Number.isFinite(a) ? `${(a / 3600).toFixed(2)} h` : "Unavailable",
                Number.isFinite(a) ? (diff ? "warning" : "good") : "bad", "oc-nozzle-hours-row");
        }
        status(hoursCard, hoursValid, hoursEqual);
        addSyncButton(hoursCard, "nozzle_hours", hoursValid, hoursEqual);

        const calibrationSummary = (filename, info) => {
            const bytes = decodeFile(info);
            if (!info?.exists || !bytes) return "Unavailable";

            const size = `${bytes.length.toLocaleString()} bytes`;
            try {
                let raw = new TextDecoder().decode(bytes);
                raw = raw.replace(/\/\*[\s\S]*?\*\//g, "");
                const values = JSON.parse(raw);

                if (filename === "extruder.json") {
                    return [
                        size,
                        `Focal offset: ${values.focal_offset ?? "not set"}`,
                        `Pixel distance: ${values.pixel_distance ?? "not set"}`,
                        ...["t0", "t1", "t2", "t3"].map(key => {
                            // flat keys (t0_offset_x/y/z) or a nested "offsets" object
                            const v = values.offsets?.[key] ||
                                (values[`${key}_offset_x`] !== undefined
                                    ? { x: values[`${key}_offset_x`],
                                        y: values[`${key}_offset_y`],
                                        z: values[`${key}_offset_z`] }
                                    : null);
                            return v
                                ? `${key.toUpperCase()}: X ${Number(v.x).toFixed(3)}, Y ${Number(v.y).toFixed(3)}, Z ${Number(v.z).toFixed(3)}`
                                : `${key.toUpperCase()}: unavailable`;
                        })
                    ].join(" · ");
                }

                return [
                    size,
                    ...Object.entries(values).map(([key, value]) => `${key}: ${value}`)
                ].join(" · ");
            } catch {
                return `${size} · Unreadable calibration data`;
            }
        };

        const renderCalibrationCard = (title, filename) => {
            const node = card(title);
            const a = filesA[filename];
            const b = filesB[filename];
            const aExists = a?.exists === true;
            const bExists = b?.exists === true;

            // External Host / Creator 5 one above the other for each value
            const dataA = calibrationSummary(filename, a);
            const dataB = hostAvailable ? calibrationSummary(filename, b) : "Unavailable";
            const diffPresent = hostAvailable && aExists !== bExists;
            const diffData = hostAvailable && aExists && bExists && dataA !== dataB;

            row(node, "External Host",
                hostAvailable && bExists ? `Present · ${fileDate(b)}` : "Unavailable",
                hostAvailable && bExists ? (diffPresent ? "warning" : "good") : "bad");
            row(node, "Creator 5",
                aExists ? `Present · ${fileDate(a)}` : "Unavailable",
                aExists ? (diffPresent ? "warning" : "good") : "bad");
            row(node, "External Host data", dataB,
                hostAvailable && bExists ? (diffData ? "warning" : "good") : "bad");
            row(node, "Creator 5 data", dataA,
                aExists ? (diffData ? "warning" : "good") : "bad");

            const valid = !!a && !!b &&
                typeof a.exists === "boolean" &&
                typeof b.exists === "boolean" &&
                (!a.exists || typeof a.data === "string") &&
                (!b.exists || typeof b.data === "string");
            const equal = valid && a.exists === b.exists &&
                (!a.exists || a.data === b.data);

            status(node, valid, equal);
            addSyncButton(node, filename === "extruder.json" ? "extruder" : "zoffset",
                valid, equal);
        };

        renderCalibrationCard("Extruder Calibration", "extruder.json");
        renderCalibrationCard("Z Offset Calibration", "zoffset.json");



        if (!hostAvailable) {
            block.appendChild(el("p", "oc-sync-note",
                "Manual synchronization is unavailable while the External Host is offline."
            ));
        }
    }

    // The page "Creator + SBC" on the touchscreen: there or not, and what is on it. Saved at once.
    async function loadTouch(change) {
        let page, problem = "";
        try {
            const response = await fetch(TOUCH_API, change ? {
                method: "POST",
                headers: { "X-OC-Update": "1", "Content-Type": "application/json" },
                body: JSON.stringify(change)
            } : { cache: "no-store" });
            page = await response.json();
            if (!response.ok) throw new Error(page.error || `HTTP ${response.status}`);
        } catch (error) {
            page = null;
            problem = error.message;
        }
        const block = document.getElementById("oc-touch");
        if (!block) return;
        const card = el("article", "oc-sync-card");
        card.appendChild(el("h4", "", "Page \"Creator + SBC\" on the touchscreen"));
        block.replaceChildren(el("h3", "", "HappyScreen"), card);
        if (!page) {
            card.appendChild(el("p", "oc-pl-message", `Not available: ${problem}`));
            return;
        }
        const tick = (text, checked, action) => {
            const line = el("label", "oc-row oc-touch-row");
            const box = el("input");
            box.type = "checkbox";
            box.checked = checked;
            box.addEventListener("change", () => { box.disabled = true; loadTouch(action(box.checked)); });
            line.append(box, el("span", "", text));
            card.appendChild(line);
        };
        tick("Add to HappyScreen", page.on, on => ({ on }));
        for (const part of page.on ? page.parts : []) {
            tick(part.text, page.items.includes(part.id), on => {
                const others = page.items.filter(id => id !== part.id);
                return { items: on ? [...others, part.id] : others };
            });
        }
        card.appendChild(el("p", "oc-pl-message", page.on
            ? `On the touchscreen: Settings, HappyPlugins. ${page.note || ""}` : "No page on the touchscreen."));
        if (change) window.setTimeout(() => loadTouch(), 3000);
    }

    // Who may open this page from another network (VPN, VLAN): a list, changed with the password
    async function openNetworks() {
        let draft, error = "";
        try {
            const response = await fetch("/api/networks", { cache: "no-store" });
            if (!response.ok) throw new Error(`HTTP ${response.status}`);
            const now = await response.json();
            draft = now.networks.join("\n");
        } catch (problem) {
            window.alert(`Unable to read the allowed networks: ${problem.message}`);
            return;
        }
        for (;;) {
            const text = await new Promise(resolve => {
                const { back, box } = modal("Allowed networks");
                const form = el("form", "oc-command-form");
                const note = el("p", "", "This page answers only to the network where the printer is. Add here the other ones that may use it.\n\nOne per line: 100.64.0.0/10 (Tailscale), 10.8.0.0/24 (a VPN), 192.168.50.0/24 (another VLAN), or a single address. The SBC has its own list, on its page.\n\nWhoever is on these networks can use this page like someone at home. Never open the port 8765 on your router.");
                note.style.whiteSpace = "pre-wrap";
                form.appendChild(note);
                if (error) form.appendChild(el("p", "oc-bad", error));
                const area = el("textarea", "oc-modal-input");
                area.rows = 5;
                area.spellcheck = false;
                area.placeholder = "none";
                area.value = draft;
                area.setAttribute("aria-label", "Allowed networks");
                form.appendChild(area);
                const close = value => { back.remove(); resolve(value); };
                const actions = el("div", "oc-pl-actions");
                const ok = el("button", "oc-pl-button primary", "Save");
                ok.type = "submit";
                const cancel = el("button", "oc-pl-button", "Cancel");
                cancel.type = "button";
                cancel.addEventListener("click", () => close(null));
                actions.append(ok, cancel);
                form.appendChild(actions);
                form.addEventListener("submit", event => { event.preventDefault(); close(area.value); });
                box.appendChild(form);
                area.focus();
            });
            if (text === null) return;
            draft = text;
            error = "";
            let wrong = "", answer;
            do {
                const login = await askLogin("Allowed networks", draft.trim() || "No other network.", "SSH account of the Creator (SOC). It is not stored.", socUser, wrong);
                if (!login) return;
                try {
                    const response = await fetch("/api/networks", {
                        method: "POST",
                        headers: { "X-OC-Update": "1", "Content-Type": "application/json" },
                        body: JSON.stringify({ ...login, networks: draft.trim().split(/[\s,;]+/).join(" ") })
                    });
                    answer = await response.json();
                } catch (problem) {
                    answer = { success: false, error: problem.message };
                }
                wrong = !answer.success && /password|user /i.test(answer.error || "") ? answer.error : "";
            } while (wrong);
            if (answer.success) return;
            error = answer.error || "Not saved";
        }
    }

    function networksRow(parent) {
        const line = el("div", "oc-row");
        line.appendChild(el("span", "oc-label", "Access from other networks"));
        const open = el("button", "oc-pl-button", "Allowed networks");
        open.type = "button";
        open.addEventListener("click", openNetworks);
        line.appendChild(open);
        parent.appendChild(line);
    }

    function render(data, pluginData, syncData) {
        keepAddresses(data);
        const content = document.getElementById("oc-dashboard-content");
        content.replaceChildren();

        renderPluginLinks(content, pluginData?.plugins);
        const printer = section(content, "Printer");
        // Rows go in a card with a subtitle, like the Toolchanges card.
        const info = el("article", "oc-sync-card oc-info-card");
        info.appendChild(el("h4", "", "Infos"));
        printer.appendChild(info);
        addressRows(info, data);

        row(info, "Klipper", data.printer.connected
            ? data.printer.state : "Disconnected",
            data.printer.connected ? "good" : "bad");
        info.lastElementChild.dataset.remote = "";
        row(info, "Print state",
            printState(data.printer.print));
        info.lastElementChild.dataset.printState = "";
        info.lastElementChild.dataset.remote = "";
        showRemote(info, data);
        row(info, "Creator 5 API",
            data.creator.reachable ? "Online" : "Offline",
            data.creator.reachable ? "good" : "bad");
        row(info, "SoC mode",
            data.soc.mode || "Unavailable",
            data.soc.mode ? "good" : "bad");
        row(info, "Screen",
            data.creator.screen || "Unknown");
        networksRow(info);
        namesRow(info);

        renderControls(printer, data);
        const external = data.external_host || {};
        row(
            info,
            "External Host",
            external.configured
                ? (external.reachable ? "Online" : "Offline")
                : "Not configured",
            external.reachable ? "good" : (external.configured ? "bad" : "")
        );
        // only with a tunneled mode to keep up with: an SBC that only runs plugins has no counters of its own
        if (data.soc.mode === "tunneled" || data.external_host?.usb !== false) renderSynchronization(content, syncData);
        else renderCounters(content, syncData);
        section(content, "HappyScreen").id = "oc-touch";
        loadTouch();

        const temps = section(content, "Temperatures");
        temps.classList.add("oc-flow");
        if (data.temperatures.external_host) {
            row(temps, "External Host", temperature(data.temperatures.external_host));
        }
        row(temps, "Mainboard", temperature(data.temperatures.mainboard));
        row(temps, "Toolhead", temperature(data.temperatures.toolhead));
        row(temps, "Nozzle", temperature(data.temperatures.nozzle));
        row(temps, "Bed", temperature(data.temperatures.bed));

        const mcus = section(content, "MCU boards");
        mcus.classList.add("oc-flow");
        for (const [name, info] of Object.entries(data.mcus)) {
            row(mcus, name.replace("mcu ", "").toUpperCase(),
                info.connected ? (info.chip || "Connected") : "Unavailable",
                info.connected ? "good" : "bad");
        }

        renderPlugins(content);

        content.appendChild(el(
            "div", "oc-footer",
            "Local dashboard"
        ));
    }

    async function refresh() {
        const content = document.getElementById("oc-dashboard-content");
        try {
            const [response, pluginsResponse, syncResponse] = await Promise.all([
                fetch(API, { cache: "no-store" }),
                fetch(PLUGINS_API, { cache: "no-store" }),
                fetch(SYNC_API, { cache: "no-store" })
            ]);
            if (!response.ok) throw new Error(`HTTP ${response.status}`);

            const data = await response.json();
            let plugins = { plugins: [], error: null };

            if (pluginsResponse.ok) {
                plugins = await pluginsResponse.json();
            } else {
                plugins.error = `Plugins API HTTP ${pluginsResponse.status}`;
            }

            let syncData = {};
            if (syncResponse.ok) {
                syncData = await syncResponse.json();
            } else {
                syncData = {
                    success: false,
                    error: `Local data API HTTP ${syncResponse.status}`
                };
            }

            render(data, plugins, syncData);
        } catch (error) {
            content.replaceChildren(
                el("p", "oc-error", `Dashboard connection error: ${error.message}`)
            );
        }
    }

    createPanel();
    refresh();
    window.setInterval(refreshAddresses, 60000);
    // an SBC that is switched on or added later
    window.setInterval(() => { if (!sbcSeen && !jobOpen) loadSbc(false); }, 60000);

})();
