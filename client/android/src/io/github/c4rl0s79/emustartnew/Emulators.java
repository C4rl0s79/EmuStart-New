package io.github.c4rl0s79.emustartnew;

import android.app.Activity;
import android.content.ActivityNotFoundException;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.SystemClock;

import androidx.core.content.FileProvider;

import java.io.File;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;

// Emulatory zainstalowane w systemie. Gracz jest w grze od zniknięcia naszego okna do jego powrotu.
final class Emulators {
    private static final String RETRO = "/com.retroarch.browser.retroactivity.RetroActivityFuture";
    private static final String[] RETROARCH = {
        "com.retroarch.aarch64" + RETRO, "com.retroarch" + RETRO, "com.retroarch.ra32" + RETRO};
    private static final String[] ARMSX2 = {
        "com.armsx2/com.armsx2.MainActivity", "come.nanodata.armsx2/com.armsx2.MainActivity",
        "com.armsx2.nightly/com.armsx2.MainActivity",
        "come.nanodata.armsx2/kr.co.iefriends.pcsx2.MainActivity"};

    private static volatile CountDownLatch left = new CountDownLatch(0);
    private static volatile CountDownLatch back = new CountDownLatch(0);

    private static volatile boolean closed;

    private Emulators() {}

    static void left() {
        left.countDown();
    }

    // Powrót liczy się dopiero po wyjściu: okno bywa wznawiane także tuż przed startem gry.
    static void back() {
        if (left.getCount() == 0) {
            back.countDown();
        }
    }

    static void closing() {
        closed = true;
        left.countDown();
        back.countDown();
    }

    private static ComponentName component(Context context, String family) {
        for (String name : family.equals("retroarch") ? RETROARCH : ARMSX2) {
            final ComponentName c = ComponentName.unflattenFromString(name);
            try {
                context.getPackageManager().getActivityInfo(c, 0);
                return c;
            } catch (PackageManager.NameNotFoundException e) {
                // następny
            }
        }
        return null;
    }

    static String find(Context context, String family) {
        final ComponentName c = component(context, family);
        return c == null ? "" : c.getPackageName();
    }

    private static String lastRom = "";

    // RetroArch otwarty w tle wraca do gry o tej samej ścieżce, a przy innej zaczyna od nowa. „/.” na początku to ten
    // sam plik pod inną ścieżką, więc gra zaczyna się od nowa.
    private static String address(String rom, boolean fresh) {
        final String other = "/." + rom;
        final boolean same = lastRom.equals(rom) || lastRom.equals(other);
        lastRom = same && !fresh ? lastRom : fresh && !lastRom.equals(other) ? other : rom;
        return lastRom;
    }

    // Pusty tekst = gracz zagrał i wrócił. Woła wątek roboczy.
    static String play(Activity activity, String family, String core, String rom, String config, boolean fresh) {
        if (!family.equals("retroarch")) {
            return start(activity, family, core, rom, config);
        }
        final String previous = lastRom;
        final String path = address(rom, fresh);
        final long from = SystemClock.elapsedRealtime();
        final String first = start(activity, family, core, path, config);
        // Starszy RetroArch przy innej grze tylko się zamyka i trzeba go otworzyć drugi raz.
        return first.isEmpty() && !path.equals(previous) && SystemClock.elapsedRealtime() - from < 4000
                ? start(activity, family, core, path, config) : first;
    }

    private static String start(Activity activity, String family, String core, String rom, String config) {
        final ComponentName c = component(activity, family);
        if (c == null) {
            return "tego emulatora nie ma już na urządzeniu";
        }
        final Intent i = new Intent(Intent.ACTION_MAIN).setComponent(c)
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        closed = false;
        left = new CountDownLatch(1);
        back = new CountDownLatch(1);
        try {
            if (family.equals("retroarch")) {
                i.putExtra("ROM", rom);
                i.putExtra("LIBRETRO", "/data/data/" + c.getPackageName() + "/cores/" + core + "_libretro_android.so");
                i.putExtra("CONFIGFILE", config);
            } else {
                final Uri uri = FileProvider.getUriForFile(activity, activity.getPackageName() + ".games", new File(rom));
                i.setAction(Intent.ACTION_VIEW).setDataAndType(uri, "application/octet-stream")
                        .addFlags(Intent.FLAG_ACTIVITY_CLEAR_TASK | Intent.FLAG_GRANT_READ_URI_PERMISSION);
            }
            activity.startActivity(i);
            if (!left.await(15, TimeUnit.SECONDS)) {
                return "emulator się nie otworzył";
            }
            back.await();
            return closed ? "program został zamknięty w trakcie gry" : "";
        } catch (ActivityNotFoundException | SecurityException | IllegalArgumentException e) {
            return "emulator nie przyjął gry: " + e.getMessage();
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
            return "przerwano";
        }
    }
}
