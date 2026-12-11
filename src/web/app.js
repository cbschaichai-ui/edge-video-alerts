/*
 * 告警页面：按所选摄像头查询告警及关联的抓拍、描述和录像。
 * 浏览器拥有页面节点、图片与描述请求及临时对象 URL，一次展开一行证据。
 * 切换、关闭或重新查询时停止播放、释放旧资源并移除展开行。
 * 抓拍面板打开期间定期查询尚未完成的描述，关闭时取消请求和定时器。
 * 前台页面定期查询所选摄像头的告警，保留现有行及正在展示的证据。
 * 人工确认和关闭通过 POST 更新告警，随后查库并原位更新对应行。
 * 每行保存自己的摄像头路由前缀，后端按路由选择数据库与 PNG 文件目录。
 * 各路实时画面独立连接和重连，切换告警来源不更改连接。
 * 录像按所选告警身份查询状态，浏览器 video 元素从同一个接口读取或拖动回放。
 */
"use strict";

const form = document.querySelector("#query-form");
const button = document.querySelector("#query-button");
const message = document.querySelector("#message");
const rows = document.querySelector("#alert-rows");
const cameraFilter = document.querySelector("#camera-filter");
const cameraSelect = document.querySelector("#camera-select");
const scopeFilter = document.querySelector("#scope-filter");
const scopeSelect = document.querySelector("#scope-select");

let dualCamera = false;
let alertScopes = [];
const alertRows = new Map();
let alertRefreshRequest = null;

const snapshotPanel = document.querySelector("#snapshot-panel");
const snapshotTitle = document.querySelector("#snapshot-title");
const snapshotMessage = document.querySelector("#snapshot-message");
const snapshotDescription = document.querySelector("#snapshot-description");
const snapshotContent = document.querySelector("#snapshot-content");
const snapshotClose = document.querySelector("#snapshot-close");
const clipPanel = document.querySelector("#clip-panel");
const clipTitle = document.querySelector("#clip-title");
const clipMessage = document.querySelector("#clip-message");
const clipVideo = document.querySelector("#clip-video");
const clipClose = document.querySelector("#clip-close");

let clipRequest = null;
let snapshotRequest = null;
let snapshotDescriptionRequest = null;
let snapshotDescriptionTimer = null;
let snapshotObjectUrl = null;
let expandedEvidence = null;

const statusNames = {
    new: "待确认",
    acknowledged: "已确认",
    closed: "已关闭"
};

const descriptionStatusNames = new Map([
    ["not_queued", "暂无抓拍描述。"],
    ["pending", "描述等待生成。"],
    ["running", "正在生成描述……"],
    ["timed_out", "描述生成超时。"],
    ["failed", "描述生成失败。"]
]);

function currentApiPrefix() {
    return dualCamera ? `/cameras/${cameraSelect.value}` : "";
}

function setQueryBusy(busy) {
    button.disabled = busy;
    cameraSelect.disabled = busy;
    scopeSelect.disabled = busy || scopeFilter.hidden || alertScopes.length === 0;
}

function formatTime(milliseconds) {
    const date = new Date(milliseconds);
    return Number.isNaN(date.getTime())
        ? "无效时间"
        : date.toLocaleString("zh-CN", { hour12: false });
}

function attachEvidencePanel(panel, ownerRow, ownerButton, closeLabel) {
    const row = document.createElement("tr");
    const cell = document.createElement("td");
    cell.colSpan = ownerRow.cells.length;
    cell.className = "evidence-cell";
    cell.appendChild(panel);
    row.appendChild(cell);
    ownerRow.after(row);
    expandedEvidence = { panel, row, ownerRow, ownerButton, openLabel: ownerButton.textContent };
    ownerButton.textContent = closeLabel;
    ownerButton.setAttribute("aria-expanded", "true");
    panel.hidden = false;
}

function detachEvidencePanel(panel) {
    panel.hidden = true;
    if (expandedEvidence?.panel !== panel) {
        return;
    }
    const { row, ownerButton, openLabel } = expandedEvidence;
    // 面板移回表格外保留媒体控件及其事件绑定，再移除空行。
    rows.closest(".table-container").before(panel);
    row.remove();
    ownerButton.textContent = openLabel;
    ownerButton.setAttribute("aria-expanded", "false");
    expandedEvidence = null;
}

function closeClip() {
    clipRequest?.abort();
    clipRequest = null;
    if (clipVideo.hasAttribute("src")) {
        clipVideo.pause();
        clipVideo.removeAttribute("src");
        clipVideo.load();
    }
    clipVideo.hidden = true;
    detachEvidencePanel(clipPanel);
}

async function showClip(identity, ownerRow, ownerButton) {
    const shouldCollapse = expandedEvidence?.ownerButton === ownerButton;
    closeClip();
    closeSnapshot();
    if (shouldCollapse) {
        return;
    }
    attachEvidencePanel(clipPanel, ownerRow, ownerButton, "收起录像");

    const controller = new AbortController();
    clipRequest = controller;
    const timeout = setTimeout(() => controller.abort(), 5000);
    const query = new URLSearchParams({
        source_id: identity.source_id,
        run_id: identity.run_id,
        zone_id: identity.zone_id
    });
    const url = `${identity.apiPrefix}/events/${identity.event_id}/clip?${query}`;

    clipTitle.textContent = `事件 ${identity.event_id} 录像`;
    clipMessage.dataset.error = "false";
    clipMessage.textContent = "正在检查录像……";
    try {
        const response = await fetch(url, { method: "HEAD", signal: controller.signal, cache: "no-store" });
        if (clipRequest !== controller) {
            return;
        }
        if (response.status === 202) {
            clipMessage.textContent = "录像仍在生成，请稍后重新打开。";
            return;
        }
        if (response.status === 404) {
            clipMessage.textContent = "该运行没有可播放的事件录像。";
            return;
        }
        if (response.status === 422) {
            throw new Error("录像生成失败，请查看采集终端输出。");
        }
        if (!response.ok) {
            throw new Error(`HTTP ${response.status}`);
        }
        clipMessage.textContent = response.headers.get("X-Event-Clip-Partial") === "1"
            ? "这段录像只包含当时已取得的画面。" : "";
        clipVideo.src = url;
        clipVideo.hidden = false;
    } catch (error) {
        if (clipRequest === controller) {
            clipMessage.dataset.error = "true";
            clipMessage.textContent = controller.signal.aborted ? "查询录像超时。" : error.message;
        }
    } finally {
        clearTimeout(timeout);
        if (clipRequest === controller) {
            clipRequest = null;
        }
    }
}

clipClose.addEventListener("click", closeClip);
clipVideo.addEventListener("error", () => {
    if (clipVideo.hasAttribute("src")) {
        clipMessage.dataset.error = "true";
        clipMessage.textContent = "浏览器无法播放这段录像。";
    }
});

async function loadSnapshotDescription(identity, query) {
    const controller = new AbortController();
    snapshotDescriptionRequest = controller;
    if (snapshotDescription.hidden) {
        snapshotDescription.hidden = false;
        snapshotDescription.textContent = "正在查询抓拍描述……";
    }

    const timeout = setTimeout(() => controller.abort(), 5000);
    const url = `${identity.apiPrefix}/alerts/${identity.event_id}/description?${query}`;

    try {
        const response = await fetch(url, {
            cache: "no-store",
            signal: controller.signal
        });

        if (!response.ok && response.status !== 404) {
            throw new Error(`HTTP ${response.status}`);
        }

        const result = response.status === 404
            ? { status: "not_queued" }
            : await response.json();

        if (snapshotDescriptionRequest !== controller) {
            return;
        }

        if (result?.status === "done" && typeof result.description === "string"
            && result.description.trim()) {
            snapshotDescription.textContent = `抓拍描述：${result.description}`;
        } else {
            snapshotDescription.textContent =
                descriptionStatusNames.get(result?.status) || "暂无可显示的抓拍描述。";
        }

        if (response.ok && (result?.status === "not_queued"
            || result?.status === "pending" || result?.status === "running")) {
            snapshotDescriptionTimer = setTimeout(() => {
                snapshotDescriptionTimer = null;
                void loadSnapshotDescription(identity, query);
            }, 2000);
        }
    } catch {
        if (snapshotDescriptionRequest === controller) {
            snapshotDescription.textContent = controller.signal.aborted
                ? "查询描述超时，请重新打开抓拍。"
                : "暂时无法查询抓拍描述。";
        }
    } finally {
        clearTimeout(timeout);
        if (snapshotDescriptionRequest === controller) {
            snapshotDescriptionRequest = null;
        }
    }
}

function closeSnapshot() {
    clearTimeout(snapshotDescriptionTimer);
    snapshotDescriptionTimer = null;
    snapshotDescriptionRequest?.abort();
    snapshotDescriptionRequest = null;
    snapshotDescription.textContent = "";
    snapshotDescription.hidden = true;

    if (snapshotRequest !== null) {
        snapshotRequest.abort();
        snapshotRequest = null;
    }

    snapshotContent.replaceChildren();

    if (snapshotObjectUrl !== null) {
        URL.revokeObjectURL(snapshotObjectUrl);
        snapshotObjectUrl = null;
    }

    detachEvidencePanel(snapshotPanel);
    snapshotTitle.textContent = "进入区域抓拍";
    snapshotMessage.textContent = "";
    snapshotMessage.dataset.error = "false";
}

async function showSnapshot(identity, ownerRow, ownerButton) {
    const shouldCollapse = expandedEvidence?.ownerButton === ownerButton;

    closeSnapshot();
    closeClip();

    if (shouldCollapse) {
        return;
    }

    attachEvidencePanel(snapshotPanel, ownerRow, ownerButton, "收起抓拍");

    const controller = new AbortController();
    snapshotRequest = controller;

    snapshotTitle.textContent =
        `事件 ${identity.event_id} · 进入区域抓拍`;
    snapshotMessage.textContent =
        `正在加载：${identity.source_id} / ` +
        `${identity.run_id} / ${identity.zone_id}`;

    const query = new URLSearchParams({
        source_id: identity.source_id,
        run_id: identity.run_id,
        zone_id: identity.zone_id
    });

    if (identity.apiPrefix !== "") {
        void loadSnapshotDescription(identity, query);
    }

    const timeout = setTimeout(() => controller.abort(), 10000);
    let objectUrl = null;

    try {
        const response = await fetch(
            `${identity.apiPrefix}/events/${identity.event_id}/snapshot?${query}`,
            {
                cache: "no-store",
                signal: controller.signal
            }
        );

        if (!response.ok) {
            throw new Error(
                response.status === 404
                    ? "该事件或其进入抓拍不存在"
                    : `HTTP ${response.status}`
            );
        }

        const contentType = response.headers.get("content-type") || "";

        if (contentType.split(";")[0].trim().toLowerCase() !== "image/png") {
            throw new Error("服务返回的内容不是 PNG 图片");
        }

        const blob = await response.blob();

        if (snapshotRequest !== controller) {
            return;
        }

        objectUrl = URL.createObjectURL(blob);

        const picture = new Image();
        picture.alt = `事件 ${identity.event_id} 的进入区域抓拍`;
        picture.src = objectUrl;

        await picture.decode();

        if (snapshotRequest !== controller) {
            return;
        }

        if (controller.signal.aborted) {
            throw new Error("图片加载超时");
        }

        snapshotContent.replaceChildren(picture);

        // 临时地址交由页面状态持有，关闭或换图时统一释放。
        snapshotObjectUrl = objectUrl;
        objectUrl = null;

        snapshotMessage.textContent =
            `来源：${identity.source_id}；运行：${identity.run_id}；` +
            `区域：${identity.zone_id}`;
    } catch (error) {
        if (snapshotRequest !== controller) {
            return;
        }

        snapshotContent.replaceChildren();
        snapshotMessage.dataset.error = "true";
        snapshotMessage.textContent = controller.signal.aborted
            ? "抓拍加载超时，请重试。"
            : `抓拍加载失败：${error.message}`;
    } finally {
        clearTimeout(timeout);

        // 未交给页面持有的图片地址，包括过期请求的结果，在此释放。
        if (objectUrl !== null) {
            URL.revokeObjectURL(objectUrl);
        }

        if (snapshotRequest === controller) {
            snapshotRequest = null;
        }
    }
}

snapshotClose.addEventListener("click", closeSnapshot);

function renderAlertAction(cell, identity, status, row) {
    row.dataset.alertStatus = status;
    cell.replaceChildren();

    if (status !== "new" && status !== "acknowledged") {
        cell.textContent = status === "closed" ? "处理完成" : "未知状态";
        return;
    }

    const action = status === "new" ? "acknowledge" : "close";
    const actionButton = document.createElement("button");
    actionButton.type = "button";
    actionButton.className = "alert-action";
    actionButton.textContent = action === "acknowledge" ? "确认告警" : "关闭告警";
    actionButton.addEventListener("click", () => {
        updateAlert(identity, action, row);
    });
    cell.appendChild(actionButton);
}

async function updateAlert(identity, action, row) {
    if (button.disabled) {
        return;
    }

    const actions = {
        acknowledge: {
            label: "确认",
            targetStatus: "acknowledged"
        },
        close: {
            label: "关闭",
            targetStatus: "closed"
        }
    };

    const operation = actions[action];

    if (!operation) {
        message.dataset.error = "true";
        message.textContent = "不支持的告警操作。";
        return;
    }

    cancelAlertRefresh();
    setQueryBusy(true);

    for (const actionButton of rows.querySelectorAll(".alert-action")) {
        actionButton.disabled = true;
    }

    message.dataset.error = "false";
    message.textContent =
        `正在${operation.label}事件 ${identity.event_id} 的告警……`;

    const query = new URLSearchParams({
        source_id: identity.source_id,
        run_id: identity.run_id,
        zone_id: identity.zone_id
    });

    const controller = new AbortController();
    const timeout = setTimeout(() => controller.abort(), 10000);
    let succeeded = false;

    try {
        const response = await fetch(
            `${identity.apiPrefix}/alerts/${identity.event_id}/${action}?${query}`,
            {
                method: "POST",
                body: "",
                cache: "no-store",
                signal: controller.signal
            }
        );

        if (!response.ok) {
            let detail = `HTTP ${response.status}`;

            if (response.status === 409) {
                detail += `：当前告警状态不允许${operation.label}`;
            } else if (response.status === 404) {
                detail += "：告警不存在";
            }

            throw new Error(detail);
        }

        const result = await response.json();

        if (result.source_id !== identity.source_id ||
            result.run_id !== identity.run_id ||
            result.zone_id !== identity.zone_id ||
            result.event_id !== identity.event_id ||
            result.status !== operation.targetStatus ||
            !["updated", "unchanged"].includes(result.result)) {
            throw new Error("服务返回的操作结果与请求不一致");
        }

        // POST 不返回更新时间，重新查库后只更新当前行，不重建列表或抓拍。
        // 页面最多展示100条，使用相同排序的上限覆盖当前行。
        query.set("limit", "100");
        const latestResponse = await fetch(`${identity.apiPrefix}/alerts?${query}`, {
            cache: "no-store",
            signal: controller.signal
        });

        if (!latestResponse.ok) {
            throw new Error(`操作已完成，但读取最新状态失败：HTTP ${latestResponse.status}`);
        }

        const latest = await latestResponse.json();
        const updated = Array.isArray(latest.alerts)
            ? latest.alerts.find((alert) => alert.event_id === identity.event_id)
            : null;

        if (latest.source_id !== identity.source_id ||
            latest.run_id !== identity.run_id ||
            latest.zone_id !== identity.zone_id ||
            !updated ||
            !["new", "acknowledged", "closed"].includes(updated.status) ||
            !Number.isSafeInteger(updated.updated_utc_ms) ||
            updated.updated_utc_ms < 0 ||
            !Number.isFinite(new Date(updated.updated_utc_ms).getTime())) {
            throw new Error("操作已完成，但未取得有效的最新告警记录");
        }

        row.cells[1].textContent = statusNames[updated.status];
        row.cells[3].textContent = formatTime(updated.updated_utc_ms);
        renderAlertAction(row.cells[5], identity, updated.status, row);
        message.textContent =
            `事件 ${identity.event_id} 操作完成，当前状态：${statusNames[updated.status]}。`;
        succeeded = true;
    } catch (error) {
        message.dataset.error = "true";
        message.textContent = controller.signal.aborted
            ? `${operation.label}请求超时，服务端可能已经完成更新。请点击“刷新告警”核实状态。`
            : `未能确认操作结果：${error.message}。请点击“刷新告警”核实状态。`;
    } finally {
        clearTimeout(timeout);
        setQueryBusy(false);

        if (succeeded) {
            for (const actionButton of rows.querySelectorAll(".alert-action")) {
                actionButton.disabled = false;
            }
        }
    }
}

function clearAlertRows() {
    closeSnapshot();
    closeClip();
    rows.replaceChildren();
    alertRows.clear();
}

function cancelAlertRefresh() {
    alertRefreshRequest?.abort();
    alertRefreshRequest = null;
}

function createAlertRow(alert, identity) {
    const row = document.createElement("tr");
    const values = [
        alert.event_id,
        statusNames[alert.status] || alert.status,
        formatTime(alert.created_utc_ms),
        formatTime(alert.updated_utc_ms)
    ];

    for (const value of values) {
        const cell = document.createElement("td");
        cell.textContent = String(value);
        row.appendChild(cell);
    }

    const evidenceCell = document.createElement("td");
    const viewButton = document.createElement("button");
    viewButton.type = "button";
    viewButton.textContent = "查看抓拍";
    viewButton.setAttribute("aria-expanded", "false");
    viewButton.setAttribute("aria-controls", "snapshot-panel");
    viewButton.addEventListener("click", () => showSnapshot(identity, row, viewButton));

    const playButton = document.createElement("button");
    playButton.type = "button";
    playButton.textContent = "播放录像";
    playButton.setAttribute("aria-expanded", "false");
    playButton.setAttribute("aria-controls", "clip-panel");
    playButton.addEventListener("click", () => showClip(identity, row, playButton));
    evidenceCell.append(viewButton, playButton);
    row.appendChild(evidenceCell);

    const actionCell = document.createElement("td");
    renderAlertAction(actionCell, identity, alert.status, row);
    row.appendChild(actionCell);
    return row;
}

function renderAlertRows(alerts, apiPrefix, scope) {
    const returnedIds = new Set();
    for (const { event_id } of alerts) {
        if (!Number.isSafeInteger(event_id) || event_id <= 0) {
            throw new Error("事件编号超出页面支持范围");
        }
        returnedIds.add(event_id);
    }

    for (const [id, row] of alertRows) {
        if (!returnedIds.has(id) && expandedEvidence?.ownerRow !== row) {
            row.remove();
            alertRows.delete(id);
        }
    }

    // 接口按事件编号降序返回。已有行原地更新，播放中的 video 节点留在原处。
    let nextRow = rows.firstElementChild;
    for (const alert of alerts) {
        const identity = {
            apiPrefix,
            source_id: scope.source_id,
            run_id: scope.run_id,
            zone_id: scope.zone_id,
            event_id: alert.event_id
        };
        const row = alertRows.get(alert.event_id);
        if (!row) {
            const added = createAlertRow(alert, identity);
            rows.insertBefore(added, nextRow);
            alertRows.set(alert.event_id, added);
            continue;
        }

        if (row.dataset.alertStatus !== alert.status) {
            row.cells[1].textContent = statusNames[alert.status] || alert.status;
            renderAlertAction(row.cells[5], identity, alert.status, row);
        }
        const updatedAt = formatTime(alert.updated_utc_ms);
        if (row.cells[3].textContent !== updatedAt) {
            row.cells[3].textContent = updatedAt;
        }
        const anchor = expandedEvidence?.ownerRow === row ? expandedEvidence.row : row;
        nextRow = anchor.nextElementSibling;
    }
}

async function queryAlerts({ background = false } = {}) {
    if (button.disabled || (background && alertRefreshRequest !== null)) {
        return;
    }

    if (!background) {
        cancelAlertRefresh();
        clearAlertRows();
    }
    if (background ? !form.checkValidity() : !form.reportValidity()) {
        if (background) {
            return;
        }
        message.dataset.error = "true";
        message.textContent = "请修正查询条件后刷新告警。";
        return;
    }

    const apiPrefix = currentApiPrefix();
    const selectedScope = alertScopes[scopeSelect.value];

    if (!selectedScope) {
        if (!background) {
            message.dataset.error = "true";
            message.textContent = "没有可用记录，请刷新页面重试。";
        }
        return;
    }

    const query = new URLSearchParams(new FormData(form));
    query.set("source_id", selectedScope.source_id);
    query.set("run_id", selectedScope.run_id);
    query.set("zone_id", selectedScope.zone_id);

    const controller = new AbortController();
    if (background) {
        alertRefreshRequest = controller;
    } else {
        setQueryBusy(true);
        message.dataset.error = "false";
        message.textContent = "正在读取告警……";
    }

    const timeout = setTimeout(() => controller.abort(), 10000);

    try {
        const response = await fetch(`${apiPrefix}/alerts?${query}`, {
            cache: "no-store",
            signal: controller.signal
        });

        if (!response.ok) {
            let detail = `HTTP ${response.status}`;

            try {
                const error = await response.json();
                detail += `：${error.message || error.error || "请求失败"}`;
            } catch {
                // 非 JSON 错误响应仍显示 HTTP 状态。
            }

            throw new Error(detail);
        }

        const data = await response.json();

        if (background && alertRefreshRequest !== controller) {
            return;
        }
        if (!Array.isArray(data.alerts) ||
            data.source_id !== selectedScope.source_id ||
            data.run_id !== selectedScope.run_id ||
            data.zone_id !== selectedScope.zone_id) {
            throw new Error("服务返回的告警列表格式不正确");
        }

        const previousCount = alertRows.size;
        renderAlertRows(data.alerts, apiPrefix, selectedScope);
        if (!background || previousCount !== alertRows.size) {
            message.dataset.error = "false";
            message.textContent = data.alerts.length === 0
                ? "这组记录下暂无告警。"
                : `本次返回 ${data.alerts.length} 条告警，按事件编号降序显示；时间为浏览器本地时间。`;
        }
        if (background && data.alerts.length === 0 && expandedEvidence === null) {
            alertScopes = [];
            scopeSelect.disabled = true;
        }
    } catch (error) {
        if (!background) {
            clearAlertRows();
            message.dataset.error = "true";
            message.textContent = error.name === "AbortError"
                ? "请求超时，请检查服务是否正常运行。"
                : `查询失败：${error.message}`;
        }
    } finally {
        clearTimeout(timeout);
        if (!background) {
            setQueryBusy(false);
        } else if (alertRefreshRequest === controller) {
            alertRefreshRequest = null;
        }
    }
}

async function loadAlertScopes({ background = false } = {}) {
    const previousScope = alertScopes[scopeSelect.value];
    const apiPrefix = currentApiPrefix();
    const controller = new AbortController();
    if (background) {
        alertRefreshRequest = controller;
    } else {
        cancelAlertRefresh();
        setQueryBusy(true);
        clearAlertRows();
        message.dataset.error = "false";
        message.textContent = "正在读取可用记录……";
    }

    const timeout = setTimeout(() => controller.abort(), 10000);

    try {
        const response = await fetch(`${apiPrefix}/alert-scopes`, {
            cache: "no-store",
            signal: controller.signal
        });

        if (!response.ok) {
            throw new Error(`HTTP ${response.status}`);
        }

        const data = await response.json();

        if (background && alertRefreshRequest !== controller) {
            return;
        }

        if (!Array.isArray(data.scopes)) {
            throw new Error("服务返回的记录范围格式不正确");
        }

        const valid = data.scopes.every((scope) =>
            scope !== null &&
            typeof scope === "object" &&
            ["source_id", "run_id", "zone_id"].every((key) =>
                typeof scope[key] === "string" &&
                scope[key].trim().length > 0
            )
        );

        if (!valid) {
            throw new Error("服务返回的记录身份不完整");
        }

        if (background && data.scopes.length === 0) {
            return;
        }

        alertScopes = data.scopes;
        scopeSelect.replaceChildren();
        scopeFilter.hidden = dualCamera && alertScopes.length <= 1;

        if (alertScopes.length === 0) {
            const option = document.createElement("option");
            option.value = "";
            option.textContent = "暂无告警记录";
            scopeSelect.appendChild(option);

            message.textContent = dualCamera
                ? `${cameraSelect.value.toUpperCase()} 暂无告警。`
                : "当前数据库尚无告警记录。";
            return;
        }

        alertScopes.forEach((scope, index) => {
            const option = document.createElement("option");
            option.value = String(index);
            option.textContent =
                `分组 ${index + 1}：${scope.source_id} / ` +
                `${scope.zone_id} / ${scope.run_id}`;
            scopeSelect.appendChild(option);
        });

        const previousIndex = previousScope ? alertScopes.findIndex((scope) =>
            scope.source_id === previousScope.source_id &&
            scope.run_id === previousScope.run_id &&
            scope.zone_id === previousScope.zone_id
        ) : -1;
        scopeSelect.value = String(Math.max(previousIndex, 0));
        scopeSelect.disabled = scopeFilter.hidden;
    } catch (error) {
        if (background) {
            return;
        }

        alertScopes = [];
        scopeSelect.replaceChildren();
        scopeFilter.hidden = dualCamera;

        const option = document.createElement("option");
        option.value = "";
        option.textContent = "记录加载失败";
        scopeSelect.appendChild(option);

        message.dataset.error = "true";
        message.textContent = error.name === "AbortError"
            ? "读取记录超时，请检查服务后刷新告警。"
            : `读取记录失败：${error.message}。请刷新告警重试。`;

        return;
    } finally {
        clearTimeout(timeout);
        if (!background) {
            setQueryBusy(false);
        } else if (alertRefreshRequest === controller) {
            alertRefreshRequest = null;
        }
    }

    await queryAlerts({ background });
}

form.addEventListener("submit", (event) => {
    event.preventDefault();
    if (!button.disabled) {
        loadAlertScopes();
    }
});
scopeSelect.addEventListener("change", () => queryAlerts());
cameraSelect.addEventListener("change", () => {
    alertScopes = [];
    loadAlertScopes();
});

function refreshAlertsAutomatically() {
    if (document.hidden || button.disabled || alertRefreshRequest !== null) {
        return;
    }
    if (alertScopes.length === 0) {
        void loadAlertScopes({ background: true });
    } else {
        void queryAlerts({ background: true });
    }
}

function connectPreview(image, reconnectButton, streamPath) {
    image.src = streamPath;
    reconnectButton.addEventListener("click", () => {
        image.src = `${streamPath}?reconnect=${Date.now()}`;
    });
}

async function startPage() {
    const controller = new AbortController();
    const timeout = setTimeout(() => controller.abort(), 10000);

    try {
        const response = await fetch("/cameras", {
            cache: "no-store",
            signal: controller.signal
        });

        // 原来的单路服务可继续使用同一套静态页面。
        if (response.ok) {
            const { cameras } = await response.json();
            if (!Array.isArray(cameras)) {
                throw new Error("服务返回的摄像头列表格式不正确");
            }
            dualCamera = cameras.includes("csi") && cameras.includes("usb");
        } else if (response.status !== 404) {
            throw new Error(`HTTP ${response.status}`);
        }
    } catch (error) {
        message.dataset.error = "true";
        message.textContent = controller.signal.aborted
            ? "读取摄像头配置超时，请刷新页面重试。"
            : `读取摄像头配置失败：${error.message}。请刷新页面重试。`;
        return;
    } finally {
        clearTimeout(timeout);
    }

    const primaryImage = document.querySelector("#live-preview");
    const primaryReconnect = document.querySelector("#live-reconnect");

    if (dualCamera) {
        document.querySelector(".live-grid").classList.add("live-grid--dual");
        cameraFilter.hidden = false;
        scopeFilter.hidden = true;
        document.querySelector("#live-csi-label").hidden = false;
        document.querySelector("#live-usb").hidden = false;
        primaryImage.alt = "CSI 摄像头实时画面";
        primaryReconnect.textContent = "重新连接 CSI";

        connectPreview(primaryImage, primaryReconnect, "/cameras/csi/live.mjpg");
        connectPreview(
            document.querySelector("#live-usb-preview"),
            document.querySelector("#live-usb-reconnect"),
            "/cameras/usb/live.mjpg"
        );
    } else {
        connectPreview(primaryImage, primaryReconnect, "/live.mjpg");
    }

    await loadAlertScopes();
    setInterval(refreshAlertsAutomatically, 4000);
}

startPage();
