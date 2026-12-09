# The native side calls this class through JNI by name. The SDK brings its own rules.
-keep class com.maningame.tenjin.TenjinBridge { public static *; }
