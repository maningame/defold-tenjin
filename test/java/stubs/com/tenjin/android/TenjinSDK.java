package com.tenjin.android;

/** The calls TenjinBridge makes; test/java.sh checks the bridge against the real SDK separately. */
public class TenjinSDK {
    public enum AppStoreType { googleplay, amazon, other }

    public static final StringBuffer CALLS = new StringBuffer();
    public static boolean cmp = false;
    public static boolean fail = false;

    private static void call(String name) {
        if (fail) {
            throw new IllegalStateException(name);
        }
        CALLS.append(name).append(' ');
    }

    public static TenjinSDK getInstance(android.content.Context context, String key) {
        call("getInstance");
        return new TenjinSDK();
    }

    public void setAppStore(AppStoreType store) {
        call("setAppStore:" + store);
    }

    public void setCacheEventSetting(boolean on) {
        call("setCacheEventSetting:" + on);
    }

    public void setCustomerUserId(String id) {
        call("setCustomerUserId");
    }

    public void setGoogleDMAParameters(boolean personalization, boolean userData) {
        call("setGoogleDMAParameters");
    }

    public void optIn() {
        call("optIn");
    }

    public void optOut() {
        call("optOut");
    }

    public boolean optInOutUsingCMP() {
        call("optInOutUsingCMP");
        return cmp;
    }

    public void connect() {
        call("connect");
    }

    public void eventWithName(String name) {
        call("eventWithName");
    }

    public void eventWithNameAndValue(String name, int value) {
        call("eventWithNameAndValue");
    }

    public void transaction(String product, String currency, int quantity, double price) {
        call("transaction");
    }

    public void transaction(String product, String currency, int quantity, double price, String data, String signature) {
        call("transactionVerified");
    }

    public String getAnalyticsInstallationId() {
        return "inst-1";
    }
}
