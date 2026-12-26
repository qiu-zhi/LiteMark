package app.litemark.LiteMark;

import android.app.Activity;
import android.content.ActivityNotFoundException;
import android.content.ContentResolver;
import android.content.Context;
import android.content.Intent;
import android.content.res.Configuration;
import android.database.Cursor;
import android.graphics.Insets;
import android.graphics.Rect;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.provider.OpenableColumns;
import android.provider.Settings;
import android.util.DisplayMetrics;
import android.util.Log;
import android.view.KeyEvent;
import android.view.View;
import android.view.WindowInsets;
import android.view.WindowManager;
import android.view.WindowMetrics;

import androidx.core.content.FileProvider;

import org.qtproject.qt.android.bindings.QtActivity;

import java.io.File;

/**
 * 墨水屏阅读器的物理侧键 → 翻页（按 C++ 翻页开关条件拦截，不吞音量调节）；
 * 提供系统打开/新意图回调、SAF 持久授权与文件名、存储权限申请和 APK 安装辅助。
 *
 * 全屏（2026-12-10）：默认主题是 decor-fits-system-windows，系统会把 Qt 的 surface
 * 让到状态栏下面，可 QWindow::safeAreaMargins() 仍然按整屏报了一遍状态栏高度 ——
 * QML 再让一次就是两条空带（用户说的"顶部大额头"）。AppController::safeArea()
 * 与下方 safeInsetsDp 都以 Qt 实际 surface 视图位置换算真正未让开的边距。
 */
public class LiteMarkActivity extends QtActivity
{
    private static final String TAG = "LiteMark";
    private static final int LEGACY_STORAGE_REQ = 4101;

    private static boolean sLibLoaded = false;

    // 由 C++ 侧导出（Java_app_litemark_LiteMark_LiteMarkActivity_nativePageKey）。
    // 返回 true 表示 C++ 当前处于可翻页状态并已接管该次按键；false 表示不拦截。
    private static native boolean nativePageKey(int dir);
    // 旋转 / 强制横屏后通知 C++ 重读逻辑屏幕尺寸。
    private static native void nativeScreenSizeChanged();
    // 应用已在运行（singleTask）收到新的 ACTION_VIEW / ACTION_EDIT 时通知 C++ 打开。
    private static native void nativeOpenUri(String uri);

    // 记录本次按下的键是否已被拦截：按下被拦截才吞对应的抬起，否则完整放行给系统，
    // 保证非阅读状态下音量键照常弹出音量面板。
    private int mInterceptedPageKeyMask = 0;

    private static void ensureNativeLoaded()
    {
        if (sLibLoaded)
            return;
        // Qt 的安卓库名带 ABI 后缀（libLiteMark_arm64-v8a.so），按 ABI 依次试；
        // 全部失败也不抛 —— 翻页键失效总比启动崩掉好。
        final String[] names = {
            "LiteMark_arm64-v8a", "LiteMark_armeabi-v7a",
            "LiteMark_x86_64", "LiteMark_x86", "LiteMark"
        };
        for (String name : names) {
            try {
                System.loadLibrary(name);
                sLibLoaded = true;
                return;
            } catch (Throwable ignored) {
                // 换下一个 ABI 的名字继续试
            }
        }
    }

    private static WindowManager windowManagerOf(Context ctx)
    {
        return (WindowManager) ctx.getSystemService(Context.WINDOW_SERVICE);
    }

    /**
     * 逻辑屏幕尺寸（dp），格式 "w,h"。收 Context 而非 Activity：
     * Qt 6.12 的 context() 在 Activity 销毁或 Service 场景可能返回 Application Context。
     */
    public static String logicalScreenSizeDp(Context ctx)
    {
        if (ctx == null)
            return "";
        try {
            final DisplayMetrics dm = ctx.getResources().getDisplayMetrics();
            final float d = dm.density > 0 ? dm.density : 1f;
            if (ctx instanceof Activity) {
                final Activity act = (Activity) ctx;
                try {
                    final View v = act.getWindow().getDecorView();
                    View measure = act.findViewById(android.R.id.content);
                    if (measure == null)
                        measure = v;
                    while (measure instanceof android.view.ViewGroup
                            && ((android.view.ViewGroup) measure).getChildCount() > 0) {
                        final View child = ((android.view.ViewGroup) measure).getChildAt(0);
                        if (child == null)
                            break;
                        measure = child;
                    }
                    final int vw = measure.getWidth();
                    final int vh = measure.getHeight();
                    if (vw > 0 && vh > 0)
                        return Math.round(vw / d) + "," + Math.round(vh / d);
                } catch (Throwable ignored) {
                    // 退回下面的 WindowMetrics
                }
            }
            int wPx = 0, hPx = 0;
            final WindowManager wm = windowManagerOf(ctx);
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
                if (wm != null) {
                    final WindowMetrics metrics = wm.getCurrentWindowMetrics();
                    final Rect b = metrics.getBounds();
                    wPx = b.width();
                    hPx = b.height();
                }
            } else if (wm != null) {
                final DisplayMetrics real = new DisplayMetrics();
                wm.getDefaultDisplay().getRealMetrics(real);
                wPx = real.widthPixels;
                hPx = real.heightPixels;
            }
            if (wPx <= 0 || hPx <= 0) {
                wPx = dm.widthPixels;
                hPx = dm.heightPixels;
            }
            return Math.round(wPx / d) + "," + Math.round(hPx / d);
        } catch (Throwable t) {
            return "";
        }
    }

    /**
     * 真正还需要让开的安全区（dp），格式 "left,top,right,bottom"。
     * 非 Activity Context 时返回 "0,0,0,0"，不强行转换。
     */
    public static String safeInsetsDp(Context ctx)
    {
        if (!(ctx instanceof Activity))
            return "0,0,0,0";
        final Activity act = (Activity) ctx;
        int left = 0, top = 0, right = 0, bottom = 0;
        try {
            final View v = act.getWindow().getDecorView();
            final WindowInsets in = v.getRootWindowInsets();
            if (in == null)
                return "0,0,0,0";
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
                final Insets bars = in.getInsets(WindowInsets.Type.systemBars());
                left = bars.left;
                top = bars.top;
                right = bars.right;
                bottom = bars.bottom;
            } else {
                left = in.getSystemWindowInsetLeft();
                top = in.getSystemWindowInsetTop();
                right = in.getSystemWindowInsetRight();
                bottom = in.getSystemWindowInsetBottom();
            }
            final int[] loc = new int[2];
            View measure = act.findViewById(android.R.id.content);
            if (measure == null)
                measure = v;
            while (measure instanceof android.view.ViewGroup
                    && ((android.view.ViewGroup) measure).getChildCount() > 0) {
                final View child = ((android.view.ViewGroup) measure).getChildAt(0);
                if (child == null)
                    break;
                measure = child;
            }
            measure.getLocationOnScreen(loc);
            final int cw = measure.getWidth();
            final int ch = measure.getHeight();
            final DisplayMetrics dm = act.getResources().getDisplayMetrics();
            final int scrW = dm.widthPixels;
            final int scrH = dm.heightPixels;
            left = Math.max(0, left - Math.max(0, loc[0]));
            top = Math.max(0, top - Math.max(0, loc[1]));
            right = Math.max(0, right - Math.max(0, scrW - (loc[0] + cw)));
            bottom = Math.max(0, bottom - Math.max(0, scrH - (loc[1] + ch)));
            final float d = dm.density > 0 ? dm.density : 1f;
            return Math.round(left / d) + "," + Math.round(top / d) + ","
                 + Math.round(right / d) + "," + Math.round(bottom / d);
        } catch (Throwable t) {
            return "0,0,0,0";
        }
    }

    /**
     * 强制收起软键盘（打开设置等浮层时调用）。
     * 收 Context；非 Activity Context 直接返回（C++ 侧已调 QInputMethod::hide()）。
     */
    public static void hideIme(final Context ctx)
    {
        if (!(ctx instanceof Activity))
            return;
        final Activity act = (Activity) ctx;
        try {
            final View v = act.getWindow().getDecorView();
            final android.view.inputmethod.InputMethodManager imm =
                    (android.view.inputmethod.InputMethodManager) act.getSystemService(
                            Activity.INPUT_METHOD_SERVICE);
            final Runnable hide = new Runnable() {
                @Override
                public void run() {
                    try {
                        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
                            act.getWindow().getInsetsController().hide(WindowInsets.Type.ime());
                        } else if (imm != null) {
                            imm.hideSoftInputFromWindow(v.getWindowToken(), 0);
                        }
                    } catch (Throwable ignored) {
                        // 忽略
                    }
                }
            };
            hide.run();
            final android.os.Handler h = new android.os.Handler(act.getMainLooper());
            h.postDelayed(hide, 60);
            h.postDelayed(hide, 160);
        } catch (Throwable ignored) {
            // 忽略
        }
    }

    /**
     * 强制弹出软键盘（用户轻点正文时调用）。收 Context，内部判 Activity。
     */
    public static void showIme(final Context ctx)
    {
        if (!(ctx instanceof Activity))
            return;
        final Activity act = (Activity) ctx;
        try {
            final View decor = act.getWindow().getDecorView();
            final android.view.inputmethod.InputMethodManager imm =
                    (android.view.inputmethod.InputMethodManager) act.getSystemService(
                            Activity.INPUT_METHOD_SERVICE);
            final Runnable show = new Runnable() {
                @Override
                public void run() {
                    try {
                        View target = act.getCurrentFocus();
                        if (target == null)
                            target = decor;
                        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
                            act.getWindow().getInsetsController().show(WindowInsets.Type.ime());
                        }
                        if (imm != null)
                            imm.showSoftInput(target, 0);
                    } catch (Throwable ignored) {
                        // 忽略
                    }
                }
            };
            show.run();
            final android.os.Handler h = new android.os.Handler(act.getMainLooper());
            h.postDelayed(show, 30);
            h.postDelayed(show, 120);
        } catch (Throwable ignored) {
            // 忽略
        }
    }

    /**
     * 冷启动 intent 的 data URI（仅 ACTION_VIEW / ACTION_EDIT 且有 data）。
     * 非 Activity Context 直接返回空串，避免读到过期 intent。
     */
    public static String currentLaunchDataUri(Context ctx)
    {
        if (!(ctx instanceof Activity))
            return "";
        try {
            final Intent in = ((Activity) ctx).getIntent();
            return validOpenUriString(in);
        } catch (Throwable t) {
            return "";
        }
    }

    private static String validOpenUriString(Intent in)
    {
        if (in == null)
            return "";
        final String action = in.getAction();
        if (!Intent.ACTION_VIEW.equals(action) && !Intent.ACTION_EDIT.equals(action))
            return "";
        final Uri data = in.getData();
        if (data == null)
            return "";
        final String scheme = data.getScheme();
        if (scheme == null)
            return "";
        if (!scheme.equalsIgnoreCase("content") && !scheme.equalsIgnoreCase("file"))
            return "";
        return data.toString();
    }

    /**
     * 热启动新 Intent（应用 singleTask 已在后台/前台）。
     * 注意：父类 QtActivityBase.onNewIntent 只调 QtNative.onNewIntent，不会更新 mIntent，
     * 所以必须先 setIntent(intent) 再调 super；C++ 侧会经去重表合并同一 URI 的重复投递。
     */
    @Override
    protected void onNewIntent(Intent intent)
    {
        if (intent != null)
            setIntent(intent);
        super.onNewIntent(intent);
        final String uri = validOpenUriString(intent);
        if (!uri.isEmpty()) {
            try {
                ensureNativeLoaded();
                nativeOpenUri(uri);
            } catch (Throwable t) {
                Log.w(TAG, "nativeOpenUri unavailable: " + t);
            }
        }
    }

    @Override
    public void onCreate(Bundle savedInstanceState)
    {
        super.onCreate(savedInstanceState);
        // **不要 setDecorFitsSystemWindows(false)**（2026-12-11 实测）：
        // 这台机器上 surface 本来就被系统压在状态栏下面（decor fits 生效），
        // 再申请 edge-to-edge 只是把「窗口位置」和「触摸坐标」拆成了两套：
        // 画面没往上走，输入事件的 y 却按整屏算，于是所有点按都整体偏上 40dp。
        // 顶部让系统自己留状态栏即可，AppController::safeArea() 也按这个前提只留底部。
    }

    @Override
    public void onConfigurationChanged(Configuration newConfig)
    {
        super.onConfigurationChanged(newConfig);
        try {
            final android.os.Handler h = new android.os.Handler(getMainLooper());
            h.postDelayed(new Runnable() {
                @Override
                public void run() {
                    try {
                        nativeScreenSizeChanged();
                    } catch (Throwable ignored) {
                        // 忽略：C++ 侧还有 QScreen::geometryChanged / orientationChanged 兜底
                    }
                }
            }, 120);
        } catch (Throwable ignored) {
            // 忽略
        }
    }

    /**
     * 应用内更新：把下载好的 APK 交给系统安装器。
     * 返回值（供 C++ 区分真实安装状态，不再把“跳授权页”说成“已打开安装界面”）：
     *   0 = 失败；1 = 已拉起系统安装器；2 = 已跳去“允许安装未知应用”授权设置页。
     */
    public static int launchApkInstaller(Context ctx, String path)
    {
        if (ctx == null || path == null)
            return 0;
        try {
            final File apk = new File(path);
            if (!apk.exists() || !apk.isFile())
                return 0;
            final Intent settings = new Intent();
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O
                    && !ctx.getPackageManager().canRequestPackageInstalls()) {
                settings.setAction(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES);
                settings.setData(Uri.parse("package:" + ctx.getPackageName()));
                settings.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
                ctx.startActivity(settings);
                return 2;
            }
            final Uri uri = FileProvider.getUriForFile(
                    ctx, ctx.getPackageName() + ".qtprovider", apk);
            final Intent intent = new Intent(Intent.ACTION_VIEW);
            intent.setDataAndType(uri, "application/vnd.android.package-archive");
            intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION
                    | Intent.FLAG_ACTIVITY_NEW_TASK);
            ctx.startActivity(intent);
            return 1;
        } catch (Throwable t) {
            Log.e(TAG, "launchApkInstaller failed: " + t);
            return 0;
        }
    }

    /** 布尔兼容包装：true 表示已拉起安装界面或授权设置页。 */
    public static boolean installApk(Context ctx, String path)
    {
        return launchApkInstaller(ctx, path) != 0;
    }

    /** 尝试为 SAF URI 申请持久读写权限（不支持持久写时退化只读；不支持持久授权时静默 false）。 */
    public static boolean takeUriPermission(Context ctx, String uriString)
    {
        if (ctx == null || uriString == null || uriString.isEmpty())
            return false;
        try {
            final Uri uri = Uri.parse(uriString);
            final ContentResolver cr = ctx.getContentResolver();
            if (cr == null)
                return false;
            try {
                cr.takePersistableUriPermission(
                        uri, Intent.FLAG_GRANT_READ_URI_PERMISSION
                                | Intent.FLAG_GRANT_WRITE_URI_PERMISSION);
                return true;
            } catch (Throwable writeDenied) {
                // 部分 provider 只给持久读权限，退一步至少保住持久读。
            }
            try {
                cr.takePersistableUriPermission(uri, Intent.FLAG_GRANT_READ_URI_PERMISSION);
                return true;
            } catch (Throwable ignored) {
                return false;
            }
        } catch (Throwable ignored) {
            return false;
        }
    }

    /** 查询 SAF 文档显示名（OpenableColumns.DISPLAY_NAME），失败返回 null。 */
    public static String displayName(Context ctx, String uriString)
    {
        if (ctx == null || uriString == null || uriString.isEmpty())
            return null;
        Cursor cursor = null;
        try {
            final Uri uri = Uri.parse(uriString);
            cursor = ctx.getContentResolver().query(
                    uri, new String[] { OpenableColumns.DISPLAY_NAME }, null, null, null);
            if (cursor != null && cursor.moveToFirst()) {
                final int idx = cursor.getColumnIndex(OpenableColumns.DISPLAY_NAME);
                if (idx >= 0) {
                    final String name = cursor.getString(idx);
                    if (name != null && !name.trim().isEmpty())
                        return name.trim();
                }
            }
            return null;
        } catch (Throwable t) {
            return null;
        } finally {
            if (cursor != null) {
                try {
                    cursor.close();
                } catch (Throwable ignored) {
                    // 忽略
                }
            }
        }
    }

    /**
     * Android 6–10（API 23–29）运行时存储权限申请。
     * 必须在 Activity 上调用 requestPermissions；无 Activity Context 时返回 false，
     * 由 C++ 回退到应用系统设置页。
     */
    public static boolean requestLegacyStoragePermissions(Context ctx)
    {
        if (!(ctx instanceof Activity) || Build.VERSION.SDK_INT < 23)
            return false;
        if (Build.VERSION.SDK_INT >= 30)
            return false;
        try {
            final String[] perms;
            if (Build.VERSION.SDK_INT < 29) {
                perms = new String[] {
                    "android.permission.READ_EXTERNAL_STORAGE",
                    "android.permission.WRITE_EXTERNAL_STORAGE"
                };
            } else {
                perms = new String[] { "android.permission.READ_EXTERNAL_STORAGE" };
            }
            ((Activity) ctx).requestPermissions(perms, LEGACY_STORAGE_REQ);
            return true;
        } catch (Throwable t) {
            Log.w(TAG, "requestLegacyStoragePermissions failed: " + t);
            return false;
        }
    }

    /** 打开“所有文件访问”系统设置（Android 11+）；处理非 Activity Context 与 ROM 差异回退。 */
    public static boolean openAllFilesSettings(Context ctx)
    {
        if (ctx == null)
            return false;
        try {
            final Intent settings = new Intent(
                    Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                    Uri.parse("package:" + ctx.getPackageName()));
            settings.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
            ctx.startActivity(settings);
            return true;
        } catch (ActivityNotFoundException nf) {
            try {
                final Intent fallback = new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION);
                fallback.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
                ctx.startActivity(fallback);
                return true;
            } catch (Throwable t2) {
                Log.e(TAG, "openAllFilesSettings fallback failed: " + t2);
                return false;
            }
        } catch (Throwable t) {
            Log.e(TAG, "openAllFilesSettings failed: " + t);
            return false;
        }
    }

    /** 打开本应用系统详情设置页（用于无 Activity Context 时让用户手动开权限）。 */
    public static boolean openAppDetailsSettings(Context ctx)
    {
        if (ctx == null)
            return false;
        try {
            final Intent intent = new Intent(
                    Settings.ACTION_APPLICATION_DETAILS_SETTINGS,
                    Uri.parse("package:" + ctx.getPackageName()));
            intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
            ctx.startActivity(intent);
            return true;
        } catch (Throwable t) {
            Log.e(TAG, "openAppDetailsSettings failed: " + t);
            return false;
        }
    }

    private static int pageKeyIndex(int code)
    {
        switch (code) {
        case KeyEvent.KEYCODE_VOLUME_DOWN:
        case KeyEvent.KEYCODE_PAGE_DOWN:
        case KeyEvent.KEYCODE_MEDIA_NEXT:
            return 0;
        case KeyEvent.KEYCODE_VOLUME_UP:
        case KeyEvent.KEYCODE_PAGE_UP:
        case KeyEvent.KEYCODE_MEDIA_PREVIOUS:
            return 1;
        default:
            return -1;
        }
    }

    private static int pageKeyDir(int code)
    {
        switch (code) {
        case KeyEvent.KEYCODE_VOLUME_DOWN:
        case KeyEvent.KEYCODE_PAGE_DOWN:
        case KeyEvent.KEYCODE_MEDIA_NEXT:
            return 1;
        default:
            return -1;
        }
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event)
    {
        if (event == null)
            return false;
        final int code = event.getKeyCode();
        final int idx = pageKeyIndex(code);
        if (idx < 0)
            return super.dispatchKeyEvent(event);
        final int bit = 1 << idx;
        final int dir = pageKeyDir(code);

        if (event.getAction() == KeyEvent.ACTION_DOWN) {
            // 由 C++ 判断是否处于可翻页状态（有编辑器 + 无弹窗 + 未弹输入法）。
            boolean intercepted = false;
            try {
                ensureNativeLoaded();
                intercepted = nativePageKey(dir);
            } catch (Throwable t) {
                intercepted = false;
            }
            if (intercepted) {
                mInterceptedPageKeyMask |= bit;
                Log.i(TAG, "pageKey consumed keycode=" + code + " dir=" + dir);
                return true;
            }
            // 未被翻页接管：完整放行给系统，音量键正常调音量。
            return super.dispatchKeyEvent(event);
        }

        if (event.getAction() == KeyEvent.ACTION_UP) {
            // 只有本次按下被拦截过，才吞掉它的抬起（否则系统按音量键松开会弹音量面板）。
            if ((mInterceptedPageKeyMask & bit) != 0) {
                mInterceptedPageKeyMask &= ~bit;
                return true;
            }
            return super.dispatchKeyEvent(event);
        }

        // 多指/其它动作：按位有拦截才吞。
        if ((mInterceptedPageKeyMask & bit) != 0)
            return true;
        return super.dispatchKeyEvent(event);
    }
}
