(() => {
  const button = document.querySelector("#language");
  const translatable = document.querySelectorAll("[data-en][data-zh]");
  const stored = localStorage.getItem("peek-site-language");
  const preferred = navigator.language.toLowerCase().startsWith("zh") ? "zh" : "en";

  function setLanguage(language) {
    const next = language === "zh" ? "zh" : "en";
    document.documentElement.lang = next === "zh" ? "zh-CN" : "en";
    document.title = next === "zh" ? "Peek — Windows 黑框闪现追踪、文件占用查询和窗口控件探查" : "Peek — Windows process tracker, file lock finder & UI inspector";
    document.querySelectorAll("[data-guide]").forEach((link) => {
      link.href = next + "/" + link.dataset.guide + ".html";
    });
    translatable.forEach((element) => {
      element.textContent = element.dataset[next];
    });
    button.textContent = next === "zh" ? "EN" : "中文";
    button.dataset.language = next;
    document.querySelectorAll("[data-preview]").forEach((image) => {
      const name = image.dataset.preview;
      image.src = next === "zh" ? `images/peek-${name}.png` : `images/peek-demo-${name}-hd.png`;
    });
    localStorage.setItem("peek-site-language", next);
  }

  button.addEventListener("click", () => {
    setLanguage(button.dataset.language === "zh" ? "en" : "zh");
  });

  setLanguage(stored || preferred);
})();
