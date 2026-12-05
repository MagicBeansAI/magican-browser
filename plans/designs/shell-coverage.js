/* Coverage is an explicit gate alongside the chrome conflict matrix. */
(() => {
  "use strict";
  const { appOrigin, audited, rows, missing } = MagicanShellCoverage;
  const $ = selector => document.querySelector(selector);
  const escape = value => String(value ?? "").replace(/[&<>"']/g, char =>
    ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" })[char]);
  const packed = location.protocol === "chrome-untrusted:" && location.hostname === "magican-app";
  if (packed) $("#coverage-host").textContent = "Select a route to open the existing Svelte screen inside the shell.";
  const render = () => {
    const query = $("#coverage-search").value.trim().toLocaleLowerCase();
    const owner = $("#coverage-owner").value;
    const blocked = new Set(missing().map(row => row.id));
    $("#coverage-result").textContent = blocked.size
      ? `BLOCKED · ${blocked.size} existing items have no shell home.`
      : `PASS · All ${rows.length} inventory rows have a shell home in Lite, Work and Power · Magician ${audited}.`;
    $("#coverage-result").dataset.blocking = String(Boolean(blocked.size));
    const shown = rows.filter(row =>
      (!owner || owner === row.owner) &&
      (!$("#coverage-blocked").checked || blocked.has(row.id)) &&
      [row.label, row.path, row.group, ...Object.values(row.home)].join(" ").toLocaleLowerCase().includes(query)
    );
    $("#coverage-table tbody").innerHTML = shown.map(row => {
      const concrete = row.owner === "svelte" && row.path?.startsWith("/") && !row.path.includes("[");
      const route = concrete && packed
        ? `<a href="${escape(appOrigin + row.path)}" data-open-route="${escape(row.id)}">${escape(row.path)}</a>`
        : row.path ? `<code>${escape(row.path)}</code>` : "Platform";
      return `<tr><th scope="row">${escape(row.label)}${blocked.has(row.id) ? ' <strong>Blocking</strong>' : ""}
        <div class="coverage-route">${route}</div></th>
        <td>${escape(row.home.lite || "Missing")}</td><td>${escape(row.home.work || "Missing")}</td>
        <td>${escape(row.home.power || "Missing")}</td><td><code>${escape(row.owner)}</code>
        ${row.reason ? `<p>${escape(row.reason)}</p>` : ""}</td></tr>`;
    }).join("") || '<tr><td colspan="5">No matching items.</td></tr>';
    $("#coverage-count").textContent = `${shown.length} rows shown`;
  };
  $("#coverage-search").addEventListener("input", render);
  $("#coverage-owner").addEventListener("change", render);
  $("#coverage-blocked").addEventListener("change", render);
  $("#coverage-table").addEventListener("click", event => {
    const link = event.target.closest("[data-open-route]");
    if (!packed || !link || event.metaKey || event.ctrlKey || event.shiftKey || event.altKey) return;
    event.preventDefault();
    document.dispatchEvent(new CustomEvent("magican:open-route", { detail: link.dataset.openRoute }));
  });
  render();
})();
