package com.maningame.tenjin;

import android.app.Activity;
import android.content.Context;
import android.os.Build;
import android.util.Log;

import com.google.android.gms.ads.identifier.AdvertisingIdClient;
import com.tenjin.android.TenjinSDK;

import java.nio.charset.StandardCharsets;
import java.util.Locale;

/**
 * The Tenjin SDK for bridge_android.cpp. Every method is called from the engine thread through JNI and never
 * throws: a Java exception reaching native code would abort the process. Text comes in as UTF-8 bytes, because
 * the modified UTF-8 of NewStringUTF cannot carry every string a game may pass.
 */
public final class TenjinBridge {
    private static final String TAG = "Tenjin";

    private static TenjinSDK sdk;
    private static Context context;
    private static TenjinSDK.AppStoreType appStore = TenjinSDK.AppStoreType.googleplay;

    // The advertising id lives only while the player agrees. Every opt-in and opt-out starts a new generation: a
    // fetch from an earlier one finds its number out of date and throws the id away
    private static final Object ID_LOCK = new Object();
    private static String advertisingId = "";
    private static int idGeneration = 0;
    private static boolean optedIn = false;

    private TenjinBridge() {
    }

    private static String text(byte[] bytes) {
        return bytes == null ? "" : new String(bytes, StandardCharsets.UTF_8);
    }

    private static boolean ready(String call) {
        if (sdk == null) {
            Log.w(TAG, call + " before the SDK was created, ignored");
            return false;
        }
        return true;
    }

    static TenjinSDK.AppStoreType parseAppStore(String store) {
        if ("amazon".equals(store)) {
            return TenjinSDK.AppStoreType.amazon;
        }
        if ("other".equals(store)) {
            return TenjinSDK.AppStoreType.other;
        }
        if (!"googleplay".equals(store)) {
            Log.w(TAG, "unknown app store '" + store + "', using googleplay");
        }
        return TenjinSDK.AppStoreType.googleplay;
    }

    public static boolean create(Activity activity, byte[] key, String store, boolean cacheEvents) {
        try {
            context = activity.getApplicationContext();
            appStore = parseAppStore(store);
            // The activity, not the application context: the SDK reads the launch intent from it
            sdk = TenjinSDK.getInstance(activity, text(key));
            // Also in the manifest meta-data; set here too so a broken manifest merge cannot leave it unspecified
            sdk.setAppStore(appStore);
            // The SDK keeps this value on the device, so it is applied on every launch
            sdk.setCacheEventSetting(cacheEvents);
            return true;
        } catch (Throwable e) {
            Log.e(TAG, "the SDK could not be created", e);
            sdk = null;
            return false;
        }
    }

    private static void applyOptIn(boolean allowed) {
        final int generation;
        synchronized (ID_LOCK) {
            if (allowed && optedIn) {
                return;
            }
            optedIn = allowed;
            generation = ++idGeneration;
            advertisingId = "";
        }
        if (allowed) {
            fetchAdvertisingId(generation);
        }
    }

    // AdvertisingIdClient must not run on the engine thread: it blocks on Google Play services
    private static void fetchAdvertisingId(final int generation) {
        final Context appContext = context;
        Thread thread = new Thread(new Runnable() {
            @Override
            public void run() {
                try {
                    synchronized (ID_LOCK) {
                        if (generation != idGeneration) {
                            return;
                        }
                    }
                    AdvertisingIdClient.Info info = AdvertisingIdClient.getAdvertisingIdInfo(appContext);
                    String id = info == null ? null : info.getId();
                    synchronized (ID_LOCK) {
                        if (generation == idGeneration) {
                            advertisingId = id == null ? "" : id;
                        }
                    }
                } catch (Throwable e) {
                    Log.w(TAG, "no advertising id: " + e);
                }
            }
        }, "tenjin-gaid");
        thread.setDaemon(true);
        thread.start();
    }

    public static void setCustomerUserId(byte[] id) {
        try {
            if (ready("setCustomerUserId")) {
                sdk.setCustomerUserId(text(id));
            }
        } catch (Throwable e) {
            Log.e(TAG, "setCustomerUserId failed", e);
        }
    }

    public static void setGoogleDma(boolean adPersonalization, boolean adUserData) {
        try {
            if (ready("setGoogleDMAParameters")) {
                sdk.setGoogleDMAParameters(adPersonalization, adUserData);
            }
        } catch (Throwable e) {
            Log.e(TAG, "setGoogleDMAParameters failed", e);
        }
    }

    // 0 opt out, 1 opt in, 2 from the consent platform. Returns whether the SDK is opted in afterwards; false when it
    // failed, since nothing may be sent without a sure yes
    public static boolean setConsent(int mode) {
        boolean allowed = false;
        try {
            if (mode == 0) {
                applyOptIn(false);
            }
            if (!ready("setConsent")) {
                return false;
            }
            if (mode == 1) {
                sdk.optIn();
                allowed = true;
            } else if (mode == 2) {
                allowed = sdk.optInOutUsingCMP();
            } else {
                sdk.optOut();
            }
        } catch (Throwable e) {
            Log.e(TAG, "setConsent failed", e);
            allowed = false;
        }
        try {
            applyOptIn(allowed);
        } catch (Throwable e) {
            Log.w(TAG, "no advertising id: " + e);
        }
        return allowed;
    }

    // The store again before every connect, as the SDK documentation prescribes
    public static void connect() {
        try {
            if (ready("connect")) {
                sdk.setAppStore(appStore);
                sdk.connect();
            }
        } catch (Throwable e) {
            Log.e(TAG, "connect failed", e);
        }
    }

    public static void event(byte[] name) {
        try {
            if (ready("event")) {
                sdk.eventWithName(text(name));
            }
        } catch (Throwable e) {
            Log.e(TAG, "event failed", e);
        }
    }

    public static void eventWithValue(byte[] name, int value) {
        try {
            if (ready("event")) {
                sdk.eventWithNameAndValue(text(name), value);
            }
        } catch (Throwable e) {
            Log.e(TAG, "event failed", e);
        }
    }

    // Verified by Tenjin when both purchase data and signature are there, otherwise reported as is
    public static void purchase(byte[] productId, byte[] currency, int quantity, double price, byte[] data,
                                byte[] signature) {
        try {
            if (!ready("purchase")) {
                return;
            }
            String purchaseData = text(data);
            String dataSignature = text(signature);
            if (!purchaseData.isEmpty() && !dataSignature.isEmpty()) {
                sdk.transaction(text(productId), text(currency), quantity, price, purchaseData, dataSignature);
            } else {
                sdk.transaction(text(productId), text(currency), quantity, price);
            }
        } catch (Throwable e) {
            Log.e(TAG, "purchase failed", e);
        }
    }

    public static String getInstallationId() {
        try {
            if (sdk != null) {
                String id = sdk.getAnalyticsInstallationId();
                return id == null ? "" : id;
            }
        } catch (Throwable e) {
            Log.e(TAG, "getAnalyticsInstallationId failed", e);
        }
        return "";
    }

    // Never blocks: "" without an opt-in and until the background fetch after it is done
    public static String getAdvertisingId() {
        synchronized (ID_LOCK) {
            return advertisingId;
        }
    }

    // bundle id, API level, Android version, app version, locale, model: one per line
    public static byte[] getDeviceInfo() {
        String bundleId = "";
        String appVersion = "";
        try {
            bundleId = context.getPackageName();
            String name = context.getPackageManager().getPackageInfo(bundleId, 0).versionName;
            appVersion = name == null ? "" : name;
        } catch (Throwable e) {
            Log.w(TAG, "no package info: " + e);
        }
        String info = bundleId + "\n" + Build.VERSION.SDK_INT + "\n" + Build.VERSION.RELEASE + "\n" + appVersion
            + "\n" + Locale.getDefault().toLanguageTag() + "\n" + Build.MODEL;
        return info.getBytes(StandardCharsets.UTF_8);
    }
}
