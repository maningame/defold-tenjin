import android.app.Activity;
import android.util.Log;

import com.google.android.gms.ads.identifier.AdvertisingIdClient;
import com.maningame.tenjin.TenjinBridge;
import com.tenjin.android.TenjinSDK;

import java.nio.charset.StandardCharsets;

/** The bridge on a plain JVM over test/java/stubs: when the advertising id is read, kept and forgotten. */
public class TenjinBridgeTest {
    private static int step = 0;

    private static void check(boolean ok, String what) {
        step++;
        if (!ok) {
            System.out.println("FAIL " + what + "\nadvertising id '" + TenjinBridge.getAdvertisingId() + "', requests "
                + AdvertisingIdClient.STARTED + "\nSDK: " + TenjinSDK.CALLS + "\nlog: " + Log.LINES);
            System.exit(1);
        }
    }

    private interface Condition {
        boolean met();
    }

    private static void await(Condition condition, String what) throws Exception {
        for (int i = 0; i < 500 && !condition.met(); ++i) {
            Thread.sleep(10);
        }
        check(condition.met(), what);
    }

    private static void awaitStarted(final int count) throws Exception {
        await(new Condition() {
            public boolean met() {
                return AdvertisingIdClient.STARTED.get() == count;
            }
        }, "request " + count + " started");
    }

    private static void answer(final int count, String id) throws Exception {
        AdvertisingIdClient.ANSWERS.add(id);
        await(new Condition() {
            public boolean met() {
                return AdvertisingIdClient.FINISHED.get() == count;
            }
        }, "request " + count + " finished");
        // The bridge stores the id right after the client returns
        Thread.sleep(50);
    }

    public static void main(String[] args) throws Exception {
        byte[] key = "KEY".getBytes(StandardCharsets.UTF_8);
        check(!TenjinBridge.setConsent(1), "no consent before the SDK is there");
        check(TenjinBridge.create(new Activity(), key, "googleplay", true), "create");
        Thread.sleep(100);
        check(AdvertisingIdClient.STARTED.get() == 0, "create does not ask for the advertising id");

        check(!TenjinBridge.setConsent(0), "opt out");
        TenjinSDK.cmp = false;
        check(!TenjinBridge.setConsent(2), "the consent platform says no");
        Thread.sleep(100);
        check(AdvertisingIdClient.STARTED.get() == 0, "nor does a refusal");

        check(TenjinBridge.setConsent(1), "opt in");
        awaitStarted(1);
        check(TenjinBridge.getAdvertisingId().isEmpty(), "never blocks");
        answer(1, "gaid-1");
        check(TenjinBridge.getAdvertisingId().equals("gaid-1"), "the id after an opt-in");
        check(TenjinBridge.setConsent(1), "opt in again");
        Thread.sleep(50);
        check(AdvertisingIdClient.STARTED.get() == 1, "is not a new request");

        TenjinBridge.setConsent(0);
        check(TenjinBridge.getAdvertisingId().isEmpty(), "forgotten on an opt-out");

        TenjinSDK.cmp = true;
        check(TenjinBridge.setConsent(2), "the consent platform says yes");
        awaitStarted(2);
        TenjinBridge.setConsent(0);
        answer(2, "gaid-late");
        check(TenjinBridge.getAdvertisingId().isEmpty(), "a late answer does not bring the id back");

        // in, out, in: the answer to the first request must not pass for the second
        TenjinBridge.setConsent(1);
        awaitStarted(3);
        TenjinBridge.setConsent(0);
        TenjinBridge.setConsent(1);
        awaitStarted(4);
        answer(3, "gaid-x");
        answer(4, "gaid-x");
        check(TenjinBridge.getAdvertisingId().equals("gaid-x"), "the second request counts");

        TenjinBridge.setConsent(0);
        TenjinBridge.setConsent(1);
        awaitStarted(5);
        answer(5, "error");
        check(TenjinBridge.getAdvertisingId().isEmpty(), "no Google Play services");

        TenjinSDK.fail = true;
        check(!TenjinBridge.setConsent(1), "a failure of the SDK is not a yes");
        check(TenjinBridge.getAdvertisingId().isEmpty(), "and leaves no id");
        TenjinBridge.connect();
        TenjinBridge.event(key);
        TenjinBridge.purchase(key, key, 1, 0.99, null, null);
        TenjinSDK.fail = false;

        TenjinSDK.CALLS.setLength(0);
        TenjinBridge.purchase(key, key, 1, 0.99, key, key);
        TenjinBridge.purchase(key, key, 1, 0.99, key, new byte[0]);
        check(TenjinSDK.CALLS.toString().equals("transactionVerified transaction "), "purchases");
        check(!Log.LINES.toString().contains("gaid") && !Log.LINES.toString().contains("KEY"), "no ids in the log");
        System.out.println("ok  TenjinBridge on a JVM: " + step + " checks");
        System.exit(0);
    }
}
