// iOS SDK bridge: TenjinSDK 1.21 (Swift package, see manifests/ios/SwiftPackages.json). Called on the engine
// thread, which is the main thread on iOS. Built without ARC, like the engine.
#if defined(DM_PLATFORM_IOS) && !defined(TENJIN_FAKE_SDK)

#undef DLIB_LOG_DOMAIN
#define DLIB_LOG_DOMAIN "Tenjin"

#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>
#import <TenjinSDK/TenjinSDK.h>

#include <dmsdk/sdk.h>
#include <dmsdk/dlib/log.h>

#include <sys/sysctl.h>

#include "platform.h"
#include "s2s.h"

namespace dmTenjin
{

static bool g_Created = false;

static NSString* ToString(const std::string& text)
{
    NSString* value = [[[NSString alloc] initWithBytes:text.data() length:text.size() encoding:NSUTF8StringEncoding]
        autorelease];
    return value ? value : @"";
}

static std::string FromString(NSString* value)
{
    const char* chars = value ? [value UTF8String] : 0;
    return chars ? std::string(chars) : std::string();
}

// A base64 receipt or a StoreKit 2 JWS is printable ASCII; extension-iap gives the raw PKCS #7 bytes
static bool IsPrintableAscii(const std::string& text)
{
    for (size_t i = 0; i < text.size(); ++i)
    {
        unsigned char c = (unsigned char)text[i];

        if (c < 0x20 || c > 0x7e)
            return false;
    }

    return true;
}

bool BridgeCreate(const SdkSettings& settings)
{
    @autoreleasepool
    {
        // app_store is Android only: an iOS build always comes from the App Store
        [TenjinSDK initialize:ToString(settings.sdk_key)];
        // The SDK keeps this value on the device, so it is applied on every launch
        [TenjinSDK setCacheEventSetting:settings.cache_events ? YES : NO];
        g_Created = true;
    }

    return true;
}

void BridgeSetCustomerUserId(const std::string& id)
{
    @autoreleasepool
    {
        [TenjinSDK setCustomerUserId:ToString(id)];
    }
}

void BridgeSetGoogleDma(bool ad_personalization, bool ad_user_data)
{
    @autoreleasepool
    {
        [[TenjinSDK sharedInstance] setGoogleDMAParametersWithAdPersonalization:ad_personalization ? YES : NO
                                                                     adUserData:ad_user_data ? YES : NO];
    }
}

bool BridgeSetConsent(Consent consent)
{
    @autoreleasepool
    {
        if (consent == CONSENT_IN)
        {
            [TenjinSDK optIn];
            return true;
        }

        if (consent == CONSENT_CMP)
            return [TenjinSDK optInOutUsingCMP];

        [TenjinSDK optOut];
        return false;
    }
}

void BridgeConnect()
{
    @autoreleasepool
    {
        [TenjinSDK connect];
    }
}

void BridgeEvent(const std::string& name)
{
    @autoreleasepool
    {
        [TenjinSDK sendEventWithName:ToString(name)];
    }
}

void BridgeEventWithValue(const std::string& name, int value)
{
    @autoreleasepool
    {
        [TenjinSDK sendEventWithName:ToString(name) andValue:(NSInteger)value];
    }
}

void BridgePurchase(const StorePurchase& p)
{
    @autoreleasepool
    {
        // %.14g with a fixed decimal point: the price the game passed, not its binary double
        std::string text = FormatPrice(p.price);
        NSDictionary* locale = @{NSLocaleDecimalSeparator : @"."};
        NSDecimalNumber* price = [NSDecimalNumber decimalNumberWithString:[NSString stringWithUTF8String:text.c_str()]
                                                                   locale:locale];
        NSString* product = ToString(p.product_id);
        NSString* currency = ToString(p.currency);

        if (p.transaction_id.empty() || p.receipt.empty())
        {
            [TenjinSDK transactionWithProductName:product
                                  andCurrencyCode:currency
                                      andQuantity:(NSInteger)p.quantity
                                     andUnitPrice:price];
            return;
        }

        NSString* transaction = ToString(p.transaction_id);

        if (IsPrintableAscii(p.receipt))
        {
            [TenjinSDK transactionWithProductName:product
                                  andCurrencyCode:currency
                                      andQuantity:(NSInteger)p.quantity
                                     andUnitPrice:price
                                 andTransactionId:transaction
                                 andBase64Receipt:ToString(p.receipt)];
        }
        else
        {
            [TenjinSDK transactionWithProductName:product
                                  andCurrencyCode:currency
                                      andQuantity:(NSInteger)p.quantity
                                     andUnitPrice:price
                                 andTransactionId:transaction
                                       andReceipt:[NSData dataWithBytes:p.receipt.data() length:p.receipt.size()]];
        }
    }
}

std::string BridgeGetInstallationId()
{
    if (!g_Created)
        return std::string();

    @autoreleasepool
    {
        return FromString([TenjinSDK getAnalyticsInstallationId]);
    }
}

// The IDFA needs App Tracking Transparency, which this extension does not ask for
std::string BridgeGetAdvertisingId()
{
    return std::string();
}

void BridgeGetDeviceInfo(DeviceInfo* info)
{
    @autoreleasepool
    {
        NSBundle* bundle = [NSBundle mainBundle];
        info->platform = "ios";
        info->bundle_id = FromString([bundle bundleIdentifier]);
        info->os_version = FromString([[UIDevice currentDevice] systemVersion]);
        info->os_version_release = info->os_version;
        // Tenjin requires it in S2S requests from iOS; it leaves the device only in them, so only with consent
        info->vendor_id = FromString([[[UIDevice currentDevice] identifierForVendor] UUIDString]);
        info->app_version = FromString([bundle objectForInfoDictionaryKey:@"CFBundleShortVersionString"]);

        NSString* language = [[NSLocale preferredLanguages] firstObject];
        info->locale = FromString(language);

        char machine[64] = {0};
        size_t size = sizeof(machine) - 1;

        if (sysctlbyname("hw.machine", machine, &size, 0, 0) == 0)
            info->device_model = machine;
    }
}

} // namespace dmTenjin

#endif
