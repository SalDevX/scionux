// Scionux's site: the bar's clock and chapter, films that play only while
// they're in view, the tour's rows, and the theme list.
"use strict";

const still = matchMedia("(prefers-reduced-motion: reduce)").matches;

// ------------------------------------------------------------ the bar

// The clock, as the bar writes it: the weekday and the time, at each minute.
const clock = document.getElementById("clock");
function tick() {
  const now = new Date();
  clock.textContent = now.toLocaleDateString(undefined, { weekday: "long" }) + " " +
    now.toLocaleTimeString([], { hour: "2-digit", minute: "2-digit", hour12: false });
  setTimeout(tick, 60000 - now.getSeconds() * 1000 - now.getMilliseconds() + 20);
}
tick();

// The chapter in view is the workspace in view.
const tags = [...document.querySelectorAll(".bar-tags a")];
const where = document.getElementById("where");
const chapters = tags.map((a) => document.querySelector(a.getAttribute("href")));
function inview() {
  let on = -1;
  chapters.forEach((c, i) => { if (c && c.getBoundingClientRect().top < innerHeight * 0.4) on = i; });
  tags.forEach((a, i) => a.classList.toggle("on", i === on));
  where.textContent = on >= 0 ? tags[on].dataset.name : "";
}
addEventListener("scroll", () => requestAnimationFrame(inview), { passive: true });
inview();

// ------------------------------------------------------------ the hero

const hero = document.getElementById("hero-video");
if (still) {
  hero.removeAttribute("src");   // the poster is its last frame
} else {
  hero.play().catch(() => {});
}

// ------------------------------------------------------------ films

// A film starts loading as it nears the screen and plays while it's on it.
function controlsInstead(v) {
  v.controls = true;
  v.removeAttribute("loop");
}
const watch = new IntersectionObserver((seen) => {
  for (const e of seen) {
    const v = e.target;
    if (e.isIntersecting) {
      if (v.dataset.src && !v.src) {
        v.src = v.dataset.src;
        if (still) controlsInstead(v);
      }
      if (!still) v.play().catch(() => {});
    } else if (!v.paused) {
      v.pause();
    }
  }
}, { rootMargin: "200px 0px", threshold: 0.25 });
document.querySelectorAll("video[data-src]").forEach((v) => watch.observe(v));

// ------------------------------------------------------------ the tour

// A chapter's rows are acted out in turn on its stage, as in the welcome's
// tour; a row picked by hand plays on its own, again and again.
document.querySelectorAll("[data-tour]").forEach((tour) => {
  const rows = [...tour.querySelectorAll("[data-play]")];
  const video = tour.querySelector(".stage video");
  let at = -1, held = false, visible = false;

  rows.forEach((b) => {
    const bar = document.createElement("span");
    bar.className = "progress";
    bar.appendChild(document.createElement("i"));
    b.appendChild(bar);
  });

  function show(i, play) {
    at = (i + rows.length) % rows.length;
    rows.forEach((b, k) => {
      b.classList.toggle("on", k === at);
      b.setAttribute("aria-pressed", k === at ? "true" : "false");
    });
    const name = rows[at].dataset.play;
    video.poster = "media/" + name + ".webp";
    video.src = "media/" + name + ".mp4";
    video.setAttribute("aria-label", rows[at].querySelector(".row-t").textContent);
    video.loop = held;
    if (play && !still) video.play().catch(() => {});
  }

  rows.forEach((b, i) => b.addEventListener("click", () => {
    held = true;
    show(i, true);
    if (still) video.play().catch(() => {});
  }));
  rows.forEach((b, i) => b.addEventListener("keydown", (e) => {
    const k = { ArrowDown: 1, ArrowRight: 1, ArrowUp: -1, ArrowLeft: -1 }[e.key];
    if (!k) return;
    e.preventDefault();
    rows[(i + k + rows.length) % rows.length].focus();
  }));

  video.addEventListener("ended", () => { if (!held && visible) show(at + 1, true); });
  video.addEventListener("timeupdate", () => {
    const fill = rows[at] && rows[at].querySelector(".progress i");
    if (fill && video.duration) fill.style.width = (100 * video.currentTime / video.duration) + "%";
  });

  new IntersectionObserver(([e]) => {
    visible = e.isIntersecting;
    if (visible) {
      if (at < 0) show(0, true);
      else if (!still) video.play().catch(() => {});
    } else {
      video.pause();
    }
  }, { threshold: 0.3 }).observe(tour);
});

// ------------------------------------------------------------ themes

// Each theme as its colours; picking one shows its preview.
const list = document.getElementById("theme-list");
const img = document.getElementById("theme-img");
const label = document.getElementById("theme-name");
const title = (n) => n.split("-").map((w) => w[0].toUpperCase() + w.slice(1)).join(" ");

function pick(item, t) {
  list.querySelectorAll(".theme-item").forEach((b) => b.setAttribute("aria-selected", b === item ? "true" : "false"));
  img.classList.add("loading");
  img.onload = () => img.classList.remove("loading");
  img.src = "themes/" + t.name + ".png";
  img.alt = "The " + title(t.name) + " theme: three windows tiled with the bar above them.";
  label.textContent = title(t.name);
}

fetch("themes.json").then((r) => r.json()).then((themes) => {
  themes.forEach((t) => {
    const b = document.createElement("button");
    b.className = "theme-item";
    b.setAttribute("role", "option");
    b.setAttribute("aria-selected", t.name === "scionux" ? "true" : "false");
    const sw = document.createElement("span");
    sw.className = "swatch";
    for (const c of [t.background, t.accent, ...t.colors]) {
      const i = document.createElement("i");
      i.style.background = c;
      sw.appendChild(i);
    }
    const name = document.createElement("span");
    name.textContent = title(t.name);
    const mode = document.createElement("span");
    mode.className = "theme-mode";
    mode.textContent = t.mode;
    b.append(sw, name, mode);
    b.addEventListener("click", () => pick(b, t));
    b.addEventListener("mouseenter", () => { new Image().src = "themes/" + t.name + ".png"; }, { once: true });
    b.addEventListener("keydown", (e) => {
      const k = { ArrowDown: 1, ArrowUp: -1 }[e.key];
      if (!k) return;
      e.preventDefault();
      const all = [...list.children], n = all[(all.indexOf(b) + k + all.length) % all.length];
      n.focus();
      n.click();
    });
    list.appendChild(b);
  });
}).catch(() => { list.hidden = true; });

// The panels' row: a side fades while there are more cards past it
document.querySelectorAll(".cards").forEach((row) => {
  const look = () => {
    const past = row.scrollWidth - row.clientWidth - row.scrollLeft;
    row.classList.toggle("more-left", row.scrollLeft > 4);
    row.classList.toggle("more-right", past > 4);
  };
  row.addEventListener("scroll", look, { passive: true });
  new ResizeObserver(look).observe(row);
  look();
});
