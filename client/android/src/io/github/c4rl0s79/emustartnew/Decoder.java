package io.github.c4rl0s79.emustartnew;

import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.ServiceConnection;
import android.os.IBinder;
import android.os.Parcel;
import android.os.ParcelFileDescriptor;
import java.util.concurrent.atomic.AtomicLong;

// Jedno uruchomienie `DecodeService`. Zamknięcie potoków bez wyniku = nie udało się go uruchomić.
final class Decoder implements ServiceConnection {
    private static final AtomicLong NEXT = new AtomicLong();

    private final Context context;
    private final String[] args;
    private final long timeout;
    private ParcelFileDescriptor input;
    private ParcelFileDescriptor output;
    private boolean bound;

    private Decoder(Context context, int input, int output, String[] args, long timeout) {
        this.context = context.getApplicationContext();
        this.input = ParcelFileDescriptor.adoptFd(input);
        this.output = ParcelFileDescriptor.adoptFd(output);
        this.args = args;
        this.timeout = timeout;
    }

    // Przejmuje oba deskryptory. Na końcu zawsze `stop`.
    static Decoder start(Context context, int input, int output, String[] args, long timeout) {
        Decoder run = new Decoder(context, input, output, args, timeout);
        run.bind();
        return run;
    }

    private synchronized void bind() {
        try {
            // Każda nazwa to osobny proces.
            bound = true;
            if (!context.bindIsolatedService(new Intent(context, DecodeService.class), Context.BIND_AUTO_CREATE,
                    "obraz" + NEXT.incrementAndGet(), Runnable::run, this)) {
                stop();
            }
        } catch (RuntimeException e) {
            stop();
        }
    }

    @Override
    public synchronized void onServiceConnected(ComponentName name, IBinder service) {
        if (input == null) {
            return;
        }
        Parcel data = Parcel.obtain();
        try {
            data.writeFileDescriptor(input.getFileDescriptor());
            data.writeFileDescriptor(output.getFileDescriptor());
            data.writeStringArray(args);
            data.writeLong(timeout);
            service.transact(DecodeService.DECODE, data, null, IBinder.FLAG_ONEWAY);
        } catch (android.os.RemoteException | RuntimeException e) {
            // zamknięte niżej potoki powiedzą o tym wywołującemu
        } finally {
            data.recycle();
            closePipes();
        }
    }

    // Proces skończył pracę; bez `unbindService` system uruchomiłby go od nowa.
    @Override
    public void onServiceDisconnected(ComponentName name) {
        stop();
    }

    @Override
    public void onBindingDied(ComponentName name) {
        stop();
    }

    @Override
    public void onNullBinding(ComponentName name) {
        stop();
    }

    synchronized void stop() {
        closePipes();
        if (bound) {
            bound = false;
            try {
                context.unbindService(this);
            } catch (RuntimeException e) {
                // już odłączony
            }
        }
    }

    private void closePipes() {
        try {
            if (input != null) {
                input.close();
            }
            if (output != null) {
                output.close();
            }
        } catch (java.io.IOException e) {
            // koniec potoku i tak następuje
        }
        input = null;
        output = null;
    }
}
