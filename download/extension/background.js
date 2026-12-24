// The key, or a click on the button, hands this page's address to
// session/sxn-download-host, which starts the download. Nothing else leaves
// the page: no cookies, no sign-in. The desktop shows how it goes; here, only
// a "!" on the button when the desktop couldn't be reached.
chrome.action.onClicked.addListener(async (tab) => {
  let ok = false;
  try {
    ok = (await chrome.runtime.sendNativeMessage("org.scionux.download", { url: tab.url })).ok;
  } catch (e) {
    console.error(e.message);
  }
  chrome.action.setBadgeText({ tabId: tab.id, text: ok ? "" : "!" });
});
