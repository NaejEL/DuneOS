(function () {
  var form = document.getElementById("flash-form");
  if (!form) return;

  var $ = function (id) { return document.getElementById(id); };
  var status = $("flash-status");
  var indexUrl = new URL(form.dataset.index, window.location.href);
  var releasesUrl = "https://github.com/NaejEL/DuneOS/releases";

  var MODE_NOTES = {
    full: "Erases the whole flash first, including /data (settings, saved WiFi).",
    update: "Keeps /data. Resets nvs and phy_init, so WiFi calibrates again."
  };

  function fail(msg) {
    status.innerHTML = "";
    status.appendChild(document.createTextNode(msg + " "));
    var a = document.createElement("a");
    a.href = releasesUrl;
    a.textContent = "Releases page";
    status.appendChild(a);
    status.appendChild(document.createTextNode("."));
  }

  function option(value, text) {
    var o = document.createElement("option");
    o.value = value;
    o.textContent = text;
    return o;
  }

  function link(href, text) {
    var a = document.createElement("a");
    a.href = href;
    a.textContent = text;
    return a;
  }

  function init(index) {
    if (!index.versions.length || !index.boards.length) {
      status.textContent = "No release published yet.";
      return;
    }
    var boardSel = $("flash-board");
    var versionSel = $("flash-version");
    var modeSel = $("flash-mode");

    index.boards.forEach(function (b) {
      boardSel.appendChild(option(b.id, b.name));
    });

    function currentBoard() {
      return index.boards.filter(function (b) { return b.id === boardSel.value; })[0];
    }

    function versionsFor(boardId) {
      return index.versions.filter(function (v) { return v.boards[boardId]; });
    }

    function fillVersions() {
      var keep = versionSel.value;
      versionSel.innerHTML = "";
      versionsFor(boardSel.value).forEach(function (v) {
        versionSel.appendChild(option(
          v.version, v.version + (v.prerelease ? " (pre-release)" : "")));
      });
      if (keep && versionsFor(boardSel.value).some(function (v) { return v.version === keep; })) {
        versionSel.value = keep;
      }
    }

    function refresh() {
      var board = currentBoard();
      $("flash-board-note").textContent = board.note;
      $("flash-mode-note").textContent = MODE_NOTES[modeSel.value];
      var version = index.versions.filter(function (v) { return v.version === versionSel.value; })[0];
      var files = version.boards[board.id];
      var key = modeSel.value === "update" ? "manifest_update" : "manifest";
      $("flash-install").setAttribute("manifest", new URL(files[key], indexUrl).href);

      var links = $("flash-links");
      links.innerHTML = "";
      links.appendChild(link(version.url, "Release notes"));
      links.appendChild(document.createTextNode(" · "));
      links.appendChild(link(new URL(files.apps, indexUrl).href, "apps.zip"));
      links.appendChild(document.createTextNode(" (unzip at the SD card root) · "));
      links.appendChild(link(new URL(files.sums, indexUrl).href, "SHA256SUMS"));
    }

    boardSel.addEventListener("change", function () { fillVersions(); refresh(); });
    versionSel.addEventListener("change", refresh);
    modeSel.addEventListener("change", refresh);

    fillVersions();
    refresh();
    status.hidden = true;
    $("flash-controls").hidden = false;
  }

  fetch(indexUrl)
    .then(function (r) {
      if (!r.ok) throw new Error("HTTP " + r.status);
      return r.json();
    })
    .then(init)
    .catch(function () { fail("Could not load the release list. See the"); });
})();
