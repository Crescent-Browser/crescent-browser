#pragma once
#include <list>
#include <string>
#include "include/cef_client.h"
class SimpleHandler : public CefClient, public CefDisplayHandler, public CefLifeSpanHandler,
 public CefRequestHandler, public CefKeyboardHandler, public CefDownloadHandler, public CefLoadHandler {
 public:
 explicit SimpleHandler(std::string item_id = "");
 static SimpleHandler* GetInstance();
 CefRefPtr<CefDisplayHandler> GetDisplayHandler() override { return this; }
 CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
 CefRefPtr<CefRequestHandler> GetRequestHandler() override { return this; }
 CefRefPtr<CefKeyboardHandler> GetKeyboardHandler() override { return this; }
 CefRefPtr<CefDownloadHandler> GetDownloadHandler() override { return this; }
 CefRefPtr<CefLoadHandler> GetLoadHandler() override { return this; }
 void OnTitleChange(CefRefPtr<CefBrowser>,const CefString&) override;
 void OnAddressChange(CefRefPtr<CefBrowser>,CefRefPtr<CefFrame>,const CefString&) override;
 void OnAfterCreated(CefRefPtr<CefBrowser>) override;
 void OnBeforeClose(CefRefPtr<CefBrowser>) override;
 bool OnBeforeBrowse(CefRefPtr<CefBrowser>,CefRefPtr<CefFrame>,CefRefPtr<CefRequest>,bool,bool) override;
 bool OnPreKeyEvent(CefRefPtr<CefBrowser>,const CefKeyEvent&,CefEventHandle,bool*) override;
 bool OnBeforeDownload(CefRefPtr<CefBrowser>,CefRefPtr<CefDownloadItem>,const CefString&,CefRefPtr<CefBeforeDownloadCallback>) override;
 void OnLoadEnd(CefRefPtr<CefBrowser>,CefRefPtr<CefFrame>,int) override;
 void OnLoadError(CefRefPtr<CefBrowser>,CefRefPtr<CefFrame>,ErrorCode,const CefString&,const CefString&) override;
 void ShowMainWindow();
 void CloseAllBrowsers(bool);
 bool IsClosing() const;
 void PlatformTitleChange(CefRefPtr<CefBrowser>,const CefString&);
 void PlatformShowWindow(CefRefPtr<CefBrowser>);
 private:
 std::string id_;
 IMPLEMENT_REFCOUNTING(SimpleHandler);
};
void CreateCrescentWindow();
