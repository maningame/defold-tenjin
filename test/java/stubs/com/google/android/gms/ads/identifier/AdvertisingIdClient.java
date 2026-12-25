package com.google.android.gms.ads.identifier;

import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.atomic.AtomicInteger;

/** Every request waits until the test answers it. */
public class AdvertisingIdClient {
    public static final AtomicInteger STARTED = new AtomicInteger();
    public static final AtomicInteger FINISHED = new AtomicInteger();
    public static final LinkedBlockingQueue<String> ANSWERS = new LinkedBlockingQueue<>();

    public static class Info {
        private final String id;

        Info(String id) {
            this.id = id;
        }

        public String getId() {
            return id;
        }
    }

    public static Info getAdvertisingIdInfo(android.content.Context context) throws java.io.IOException {
        STARTED.incrementAndGet();
        try {
            String id = ANSWERS.take();
            if ("error".equals(id)) {
                throw new java.io.IOException("no Google Play services");
            }
            return new Info(id);
        } catch (InterruptedException e) {
            throw new java.io.IOException(e);
        } finally {
            FINISHED.incrementAndGet();
        }
    }
}
