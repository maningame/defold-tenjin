// What the glue (tenjin.cpp) needs from a platform.
//   SDK bridge: bridge_android.cpp (+ TenjinBridge.java), bridge_ios.mm, bridge_fake.cpp (TENJIN_FAKE_SDK)
//   network and file: transport_socket.cpp, storage_file.cpp
// The host tests replace all of it (test/host/tenjin_host.cpp).
#ifndef DM_TENJIN_PLATFORM_H
#define DM_TENJIN_PLATFORM_H

#if defined(DM_PLATFORM_ANDROID) || defined(DM_PLATFORM_IOS) || defined(TENJIN_FAKE_SDK) || defined(TENJIN_HOST)
#define TENJIN_SUPPORTED
#endif

#include <stddef.h>
#include <stdint.h>
#include <string>

namespace dmTenjin
{

enum Consent
{
    CONSENT_OUT = 0,
    CONSENT_IN = 1,
    CONSENT_CMP = 2,
};

struct SdkSettings
{
    std::string sdk_key;
    std::string app_store;
    bool cache_events;
};

// A purchase through the SDK, verified by Tenjin when the store receipt is there
struct StorePurchase
{
    std::string product_id;
    std::string currency;
    int quantity;
    double price;
    std::string receipt; // may be binary (iOS app receipt)
    std::string signature;
    std::string transaction_id;
};

// Fixed for the process; everything the S2S request needs except the SDK ids
struct DeviceInfo
{
    std::string bundle_id;
    std::string platform;
    std::string os_version;
    std::string os_version_release;
    std::string app_version;
    std::string locale;
    std::string device_model;
};

// SDK bridge. Create runs once per process; false when the SDK is not there
bool BridgeCreate(const SdkSettings& settings);
void BridgeSetCustomerUserId(const std::string& id);
void BridgeSetGoogleDma(bool ad_personalization, bool ad_user_data);
// Returns whether the SDK is opted in afterwards (for CONSENT_CMP: what the consent platform said)
bool BridgeSetConsent(Consent consent);
void BridgeConnect();
void BridgeEvent(const std::string& name);
void BridgeEventWithValue(const std::string& name, int value);
void BridgePurchase(const StorePurchase& purchase);
std::string BridgeGetInstallationId();
std::string BridgeGetAdvertisingId();
void BridgeGetDeviceInfo(DeviceInfo* info);

// Network: one POST at a time on a thread of its own. Send never blocks; the answer comes back through Poll.
// sent: some of the request was written to the socket, so Tenjin may have it
struct Answer
{
    uint32_t id;
    int status;
    bool sent;
    std::string body;
};

bool TransportInit(const std::string& url, const std::string& user_agent);
void TransportSend(uint32_t id, const std::string& query);
bool TransportPoll(Answer* answer);
void TransportFinal();

// The saved S2S queue
void StorageSetPath(const std::string& path);
bool StorageLoad(std::string* data);
bool StorageSave(const std::string& data, std::string* error);

} // namespace dmTenjin

#endif
