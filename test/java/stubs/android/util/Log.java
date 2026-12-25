package android.util;

public class Log {
    public static final StringBuffer LINES = new StringBuffer();

    public static int w(String tag, String message) {
        LINES.append(message).append('\n');
        return 0;
    }

    public static int e(String tag, String message, Throwable error) {
        LINES.append(message).append(' ').append(error).append('\n');
        return 0;
    }
}
