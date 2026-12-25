// Stand-in SDK for test builds (TENJIN_FAKE_SDK through an app manifest, see test/e2e): logs every call so the
// end-to-end run can check them, and gives fixed device ids. Settings for the run:
//   tenjin.test_installation_id   the analytics installation id, "" to test waiting for it
#if defined(TENJIN_FAKE_SDK) && !defined(TENJIN_HOST)

#undef DLIB_LOG_DOMAIN
#define DLIB_LOG_DOMAIN "Tenjin"

#include <dmsdk/sdk.h>
#include <dmsdk/dlib/log.h>

#include "platform.h"

namespace dmTenjin
{

static std::string g_InstallationId;
static bool g_Created = false;
static bool g_OptedIn = false;

bool BridgeCreate(const SdkSettings& settings)
{
    (void)settings;
    g_Created = true;
    dmLogInfo("fake sdk: create app_store=%s cache_events=%d", settings.app_store.c_str(), settings.cache_events);
    return true;
}

void BridgeSetInstallationIdForTest(const std::string& id)
{
    g_InstallationId = id;
}

void BridgeSetCustomerUserId(const std::string& id)
{
    dmLogInfo("fake sdk: customer_user_id %s", id.c_str());
}

void BridgeSetGoogleDma(bool ad_personalization, bool ad_user_data)
{
    dmLogInfo("fake sdk: google_dma %d %d", ad_personalization, ad_user_data);
}

bool BridgeSetConsent(Consent consent)
{
    dmLogInfo("fake sdk: consent %d", (int)consent);
    g_OptedIn = consent == CONSENT_IN;
    return g_OptedIn;
}

void BridgeConnect()
{
    dmLogInfo("fake sdk: connect");
}

void BridgeEvent(const std::string& name)
{
    dmLogInfo("fake sdk: event %s", name.c_str());
}

void BridgeEventWithValue(const std::string& name, int value)
{
    dmLogInfo("fake sdk: event %s %d", name.c_str(), value);
}

void BridgePurchase(const StorePurchase& p)
{
    dmLogInfo("fake sdk: purchase %s %s %d %.14g receipt=%u signature=%u transaction=%s", p.product_id.c_str(),
              p.currency.c_str(), p.quantity, p.price, (unsigned)p.receipt.size(), (unsigned)p.signature.size(),
              p.transaction_id.c_str());
}

std::string BridgeGetInstallationId()
{
    return g_Created ? g_InstallationId : std::string();
}

std::string BridgeGetAdvertisingId()
{
    return g_Created && g_OptedIn ? "00000000-0000-4000-8000-0000000000aa" : "";
}

void BridgeGetDeviceInfo(DeviceInfo* info)
{
    info->bundle_id = "com.maningame.tenjin.example";
    info->platform = "android";
    info->os_version = "34";
    info->os_version_release = "14";
    info->app_version = "1.0.0";
    info->locale = "ru-RU";
    info->device_model = "Fake Phone";
}

} // namespace dmTenjin

#endif
