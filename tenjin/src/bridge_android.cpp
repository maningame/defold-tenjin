// Android SDK bridge: com.maningame.tenjin.TenjinBridge over JNI. The class and its methods are looked up once;
// every call checks for a pending Java exception, since the next JNI call with one pending aborts the process.
// Text goes as byte[] (UTF-8), see TenjinBridge.
#if defined(DM_PLATFORM_ANDROID) && !defined(TENJIN_FAKE_SDK)

#undef DLIB_LOG_DOMAIN
#define DLIB_LOG_DOMAIN "Tenjin"

#include <dmsdk/sdk.h>
#include <dmsdk/dlib/android.h>
#include <dmsdk/dlib/log.h>

#include "platform.h"

namespace dmTenjin
{

struct Methods
{
    jclass bridge; // global ref
    jmethodID create;
    jmethodID set_customer_user_id;
    jmethodID set_google_dma;
    jmethodID set_consent;
    jmethodID connect;
    jmethodID event;
    jmethodID event_with_value;
    jmethodID purchase;
    jmethodID get_installation_id;
    jmethodID get_advertising_id;
    jmethodID get_device_info;
};

static Methods g_Methods;

static bool CheckJavaException(JNIEnv* env)
{
    if (!env->ExceptionCheck())
        return false;

    env->ExceptionDescribe();
    env->ExceptionClear();
    return true;
}

static jbyteArray NewBytes(JNIEnv* env, const std::string& text)
{
    jbyteArray array = env->NewByteArray((jsize)text.size());

    if (array && !text.empty())
        env->SetByteArrayRegion(array, 0, (jsize)text.size(), (const jbyte*)text.data());

    return array;
}

static std::string CopyString(JNIEnv* env, jstring value)
{
    std::string out;

    if (!value)
        return out;

    const char* chars = env->GetStringUTFChars(value, 0);

    if (chars)
    {
        out = chars;
        env->ReleaseStringUTFChars(value, chars);
    }

    env->DeleteLocalRef(value);
    return out;
}

static bool LoadMethods(JNIEnv* env)
{
    jclass bridge = dmAndroid::LoadClass(env, "com.maningame.tenjin.TenjinBridge");

    if (CheckJavaException(env) || !bridge)
    {
        dmLogError("can't load com.maningame.tenjin.TenjinBridge");
        return false;
    }

    Methods m;
    m.create = env->GetStaticMethodID(bridge, "create", "(Landroid/app/Activity;[BLjava/lang/String;Z)Z");
    m.set_customer_user_id = env->GetStaticMethodID(bridge, "setCustomerUserId", "([B)V");
    m.set_google_dma = env->GetStaticMethodID(bridge, "setGoogleDma", "(ZZ)V");
    m.set_consent = env->GetStaticMethodID(bridge, "setConsent", "(I)Z");
    m.connect = env->GetStaticMethodID(bridge, "connect", "()V");
    m.event = env->GetStaticMethodID(bridge, "event", "([B)V");
    m.event_with_value = env->GetStaticMethodID(bridge, "eventWithValue", "([BI)V");
    m.purchase = env->GetStaticMethodID(bridge, "purchase", "([B[BID[B[B)V");
    m.get_installation_id = env->GetStaticMethodID(bridge, "getInstallationId", "()Ljava/lang/String;");
    m.get_advertising_id = env->GetStaticMethodID(bridge, "getAdvertisingId", "()Ljava/lang/String;");
    m.get_device_info = env->GetStaticMethodID(bridge, "getDeviceInfo", "()[B");

    if (CheckJavaException(env) || !m.create || !m.set_customer_user_id || !m.set_google_dma || !m.set_consent ||
        !m.connect || !m.event || !m.event_with_value || !m.purchase || !m.get_installation_id ||
        !m.get_advertising_id || !m.get_device_info)
    {
        dmLogError("com.maningame.tenjin.TenjinBridge does not match the native side");
        env->DeleteLocalRef(bridge);
        return false;
    }

    m.bridge = (jclass)env->NewGlobalRef(bridge);
    env->DeleteLocalRef(bridge);
    g_Methods = m;
    return g_Methods.bridge != 0;
}

bool BridgeCreate(const SdkSettings& settings)
{
    dmAndroid::ThreadAttacher attacher;
    JNIEnv* env = attacher.GetEnv();

    if (!env || (!g_Methods.bridge && !LoadMethods(env)))
        return false;

    jbyteArray key = NewBytes(env, settings.sdk_key);
    jstring store = env->NewStringUTF(settings.app_store.c_str());
    jboolean ok = JNI_FALSE;

    if (!CheckJavaException(env) && key && store)
    {
        ok = env->CallStaticBooleanMethod(g_Methods.bridge, g_Methods.create, attacher.GetActivity()->clazz, key,
                                          store, settings.cache_events ? JNI_TRUE : JNI_FALSE);

        if (CheckJavaException(env))
            ok = JNI_FALSE;
    }

    if (key)
        env->DeleteLocalRef(key);
    if (store)
        env->DeleteLocalRef(store);

    return ok == JNI_TRUE;
}

// One byte[] argument: setCustomerUserId, event
static void CallWithBytes(jmethodID method, const std::string& text)
{
    if (!g_Methods.bridge)
        return;

    dmAndroid::ThreadAttacher attacher;
    JNIEnv* env = attacher.GetEnv();

    if (!env)
        return;

    jbyteArray bytes = NewBytes(env, text);

    if (!CheckJavaException(env) && bytes)
    {
        env->CallStaticVoidMethod(g_Methods.bridge, method, bytes);
        CheckJavaException(env);
    }

    if (bytes)
        env->DeleteLocalRef(bytes);
}

void BridgeSetCustomerUserId(const std::string& id)
{
    CallWithBytes(g_Methods.set_customer_user_id, id);
}

void BridgeSetGoogleDma(bool ad_personalization, bool ad_user_data)
{
    if (!g_Methods.bridge)
        return;

    dmAndroid::ThreadAttacher attacher;
    JNIEnv* env = attacher.GetEnv();

    if (!env)
        return;

    env->CallStaticVoidMethod(g_Methods.bridge, g_Methods.set_google_dma, ad_personalization ? JNI_TRUE : JNI_FALSE,
                              ad_user_data ? JNI_TRUE : JNI_FALSE);
    CheckJavaException(env);
}

bool BridgeSetConsent(Consent consent)
{
    if (!g_Methods.bridge)
        return false;

    dmAndroid::ThreadAttacher attacher;
    JNIEnv* env = attacher.GetEnv();

    if (!env)
        return false;

    jboolean opted_in = env->CallStaticBooleanMethod(g_Methods.bridge, g_Methods.set_consent, (jint)consent);
    return !CheckJavaException(env) && opted_in == JNI_TRUE;
}

void BridgeConnect()
{
    if (!g_Methods.bridge)
        return;

    dmAndroid::ThreadAttacher attacher;
    JNIEnv* env = attacher.GetEnv();

    if (!env)
        return;

    env->CallStaticVoidMethod(g_Methods.bridge, g_Methods.connect);
    CheckJavaException(env);
}

void BridgeEvent(const std::string& name)
{
    CallWithBytes(g_Methods.event, name);
}

void BridgeEventWithValue(const std::string& name, int value)
{
    if (!g_Methods.bridge)
        return;

    dmAndroid::ThreadAttacher attacher;
    JNIEnv* env = attacher.GetEnv();

    if (!env)
        return;

    jbyteArray bytes = NewBytes(env, name);

    if (!CheckJavaException(env) && bytes)
    {
        env->CallStaticVoidMethod(g_Methods.bridge, g_Methods.event_with_value, bytes, (jint)value);
        CheckJavaException(env);
    }

    if (bytes)
        env->DeleteLocalRef(bytes);
}

void BridgePurchase(const StorePurchase& p)
{
    if (!g_Methods.bridge)
        return;

    dmAndroid::ThreadAttacher attacher;
    JNIEnv* env = attacher.GetEnv();

    if (!env)
        return;

    jbyteArray product = NewBytes(env, p.product_id);
    jbyteArray currency = NewBytes(env, p.currency);
    jbyteArray data = NewBytes(env, p.receipt);
    jbyteArray signature = NewBytes(env, p.signature);

    if (!CheckJavaException(env) && product && currency && data && signature)
    {
        env->CallStaticVoidMethod(g_Methods.bridge, g_Methods.purchase, product, currency, (jint)p.quantity,
                                  (jdouble)p.price, data, signature);
        CheckJavaException(env);
    }

    if (product)
        env->DeleteLocalRef(product);
    if (currency)
        env->DeleteLocalRef(currency);
    if (data)
        env->DeleteLocalRef(data);
    if (signature)
        env->DeleteLocalRef(signature);
}

static std::string CallString(jmethodID method)
{
    if (!g_Methods.bridge)
        return std::string();

    dmAndroid::ThreadAttacher attacher;
    JNIEnv* env = attacher.GetEnv();

    if (!env)
        return std::string();

    jstring value = (jstring)env->CallStaticObjectMethod(g_Methods.bridge, method);

    if (CheckJavaException(env))
        return std::string();

    return CopyString(env, value);
}

std::string BridgeGetInstallationId()
{
    return CallString(g_Methods.get_installation_id);
}

std::string BridgeGetAdvertisingId()
{
    return CallString(g_Methods.get_advertising_id);
}

void BridgeGetDeviceInfo(DeviceInfo* info)
{
    info->platform = "android";

    if (!g_Methods.bridge)
        return;

    dmAndroid::ThreadAttacher attacher;
    JNIEnv* env = attacher.GetEnv();

    if (!env)
        return;

    jbyteArray array = (jbyteArray)env->CallStaticObjectMethod(g_Methods.bridge, g_Methods.get_device_info);

    if (CheckJavaException(env) || !array)
        return;

    jsize length = env->GetArrayLength(array);
    std::string text((size_t)length, '\0');

    if (length > 0)
        env->GetByteArrayRegion(array, 0, length, (jbyte*)&text[0]);

    env->DeleteLocalRef(array);

    std::string* fields[] = {&info->bundle_id,   &info->os_version, &info->os_version_release,
                             &info->app_version, &info->locale,     &info->device_model};
    size_t start = 0;

    for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); ++i)
    {
        size_t end = text.find('\n', start);

        if (end == std::string::npos)
            end = text.size();

        if (start <= text.size())
            fields[i]->assign(text, start, end - start);

        start = end + 1;
    }
}

} // namespace dmTenjin

#endif
