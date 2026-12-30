package io.github.c4rl0s79.emustartnew;

import android.Manifest;
import android.app.Activity;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.content.pm.ServiceInfo;
import android.os.Build;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.PowerManager;
import android.util.Log;

// Pobieranie gry trwa przy zgaszonym ekranie i w tle, a powiadomienie pokazuje jego postęp. Sama praca jest w C++;
// usługa tylko mówi systemowi, że program ma działać. Wszystko na wątku głównym.
public final class DownloadService extends Service {
    private static final String CHANNEL = "pobieranie";
    private static final int ID = 1;

    private static DownloadService running;
    private static boolean starting;
    private static boolean asked;
    private static String title = ""; // pusty = nic się nie pobiera
    private static int percent = -1;

    private PowerManager.WakeLock awake;

    // Pusty tytuł kończy usługę.
    static void show(Context context, String game, int done) {
        new Handler(Looper.getMainLooper()).post(() -> {
            title = game;
            percent = done;
            if (running != null) {
                if (title.isEmpty()) {
                    running.stopSelf();
                } else {
                    running.getSystemService(NotificationManager.class).notify(ID, running.notification());
                }
            } else if (!title.isEmpty() && !starting) {
                start(context);
            }
        });
    }

    private static void start(Context context) {
        if (!asked && Build.VERSION.SDK_INT >= 33 && context instanceof Activity
                && context.checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS)
                        != PackageManager.PERMISSION_GRANTED) {
            ((Activity) context).requestPermissions(new String[] {Manifest.permission.POST_NOTIFICATIONS}, ID);
        }
        asked = true;
        try {
            context.startForegroundService(new Intent(context, DownloadService.class));
            starting = true;
        } catch (IllegalStateException e) {
            // Program jest w tle: pobieranie dokończy się po powrocie do niego.
            Log.w("EmuStart", "pobieranie bez powiadomienia: " + e.getMessage());
        }
    }

    @Override
    public void onCreate() {
        running = this;
        starting = false;
        getSystemService(NotificationManager.class).createNotificationChannel(
                new NotificationChannel(CHANNEL, "Pobieranie gier", NotificationManager.IMPORTANCE_LOW));
        awake = getSystemService(PowerManager.class).newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "EmuStart:pobieranie");
        awake.acquire();
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        // Zawsze najpierw `startForeground`: bez niego system zamyka program, także gdy praca już się skończyła.
        try {
            startForeground(ID, notification(), ServiceInfo.FOREGROUND_SERVICE_TYPE_DATA_SYNC);
        } catch (IllegalStateException e) {
            // Wyczerpany dobowy limit (Android 15): pobieranie trwa, dopóki program jest na ekranie.
            Log.w("EmuStart", "pobieranie bez powiadomienia: " + e.getMessage());
            stopSelf();
            return START_NOT_STICKY;
        }
        if (title.isEmpty()) {
            stopSelf();
        }
        return START_NOT_STICKY;
    }

    // Android 15: limit czasu pracy w tle na dobę. Reszta pobierze się po otwarciu programu.
    @Override
    public void onTimeout(int startId, int type) {
        stopSelf();
    }

    @Override
    public void onDestroy() {
        running = null;
        awake.release();
    }

    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }

    private Notification notification() {
        final PendingIntent open = PendingIntent.getActivity(this, 0, new Intent(this, MainActivity.class),
                PendingIntent.FLAG_IMMUTABLE);
        return new Notification.Builder(this, CHANNEL)
                .setSmallIcon(android.R.drawable.stat_sys_download)
                .setContentTitle(title)
                .setContentText(percent < 0 ? "Przygotowanie" : "Pobieranie: " + percent + "%")
                .setProgress(100, Math.max(percent, 0), percent < 0)
                .setOngoing(true)
                .setOnlyAlertOnce(true)
                .setContentIntent(open)
                .build();
    }
}
