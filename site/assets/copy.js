// The copy button of a command bar (_includes/cmd.html): copies the command,
// says so for a moment. Shown only here — a page without scripts has the
// command to select and no button that does nothing.
(function () {
  function copy(text) {
    if (navigator.clipboard && window.isSecureContext) return navigator.clipboard.writeText(text);
    return new Promise(function (done, failed) { // (an older browser, or a page not served over https)
      var box = document.createElement("textarea");
      box.value = text;
      box.setAttribute("readonly", "");
      box.style.cssText = "position:fixed;top:0;left:0;opacity:0";
      document.body.appendChild(box);
      box.select();
      var ok = false;
      try { ok = document.execCommand("copy"); } catch (e) { ok = false; }
      document.body.removeChild(box);
      if (ok) done(); else failed();
    });
  }
  function select(code) { // what the user copies by hand when the browser refuses
    var range = document.createRange();
    range.selectNodeContents(code);
    var sel = window.getSelection();
    sel.removeAllRanges();
    sel.addRange(range);
  }
  var bars = document.querySelectorAll(".cmd");
  for (var i = 0; i < bars.length; i++) (function (bar) {
    var code = bar.querySelector("code"), button = bar.querySelector(".cmd-copy"), said = bar.querySelector(".cmd-said");
    if (!code || !button) return;
    var timer = 0;
    function say(state, words) {
      bar.setAttribute("data-state", state);
      said.textContent = words;
      clearTimeout(timer);
      timer = setTimeout(function () { bar.removeAttribute("data-state"); said.textContent = ""; }, 2000);
    }
    button.hidden = false;
    button.addEventListener("click", function () {
      copy(code.textContent).then(
        function () { say("copied", "Copied"); },
        function () { select(code); say("failed", "Press Ctrl+C"); });
    });
  })(bars[i]);
})();
