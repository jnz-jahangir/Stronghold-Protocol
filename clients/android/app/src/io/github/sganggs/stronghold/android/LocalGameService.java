package io.github.sganggs.stronghold.android;

import android.app.Service;
import android.content.Intent;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.Message;
import android.os.Messenger;
import android.os.Process;
import android.os.RemoteException;
import android.os.SystemClock;
import android.util.Log;

import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.concurrent.atomic.AtomicInteger;

public final class LocalGameService extends Service {
  static final int START = 1;
  static final int READY = 2;
  static final int ERROR = 3;
  static final String MESSAGE = "message";
  static final String PORT = "port";
  private static final int LOCAL_PORT = 34083;

  private final Handler main = new Handler(Looper.getMainLooper());
  private final Messenger endpoint = new Messenger(new Handler(Looper.getMainLooper(), this::receive));
  private Messenger client;
  private boolean started;
  private int status;
  private String errorMessage;

  private static native int runNode(String script, String readyFile, int port);

  @Override public IBinder onBind(Intent intent) {
    return endpoint.getBinder();
  }

  @Override public void onDestroy() {
    super.onDestroy();
    Process.killProcess(Process.myPid());
  }

  private boolean receive(Message message) {
    if (message.what != START) return false;
    client = message.replyTo;
    if (status != 0) sendStatus();
    if (!started) {
      started = true;
      new Thread(this::startGame, "Prepare game").start();
    }
    return true;
  }

  private void sendStatus() {
    if (client == null) return;
    Message reply = Message.obtain(null, status);
    if (status == READY) reply.getData().putInt(PORT, LOCAL_PORT);
    if (status == ERROR) reply.getData().putString(MESSAGE, errorMessage);
    try {
      client.send(reply);
    } catch (RemoteException ignored) {
      client = null;
    }
  }

  private void failure(String detail) {
    main.post(() -> {
      status = ERROR;
      errorMessage = detail;
      sendStatus();
    });
  }

  private void startGame() {
    Path readyFile = null;
    try {
      Path runtime = BundledGame.prepare(this);
      readyFile = Files.createTempFile(getCacheDir().toPath(), "stronghold-", ".ready");
      Path signal = readyFile;
      System.loadLibrary("stronghold");
      AtomicInteger exitCode = new AtomicInteger(Integer.MIN_VALUE);
      new Thread(() -> {
        int code = runNode(runtime.resolve("stronghold-android.mjs").toString(), signal.toString(), LOCAL_PORT);
        exitCode.set(code);
        failure("Node.js · " + code);
      }, "Stronghold Node.js").start();

      long deadline = SystemClock.elapsedRealtime() + 45_000;
      while (SystemClock.elapsedRealtime() < deadline) {
        if (exitCode.get() != Integer.MIN_VALUE) return;
        if (Integer.toString(LOCAL_PORT).equals(new String(Files.readAllBytes(signal), StandardCharsets.US_ASCII))) {
          main.post(() -> {
            if (status == ERROR) return;
            status = READY;
            sendStatus();
          });
          return;
        }
        SystemClock.sleep(100);
      }
      failure("Node.js · " + getString(R.string.start_timeout));
    } catch (IOException | RuntimeException | LinkageError error) {
      Log.e("StrongholdNode", "Unable to start local game", error);
      failure(error.getLocalizedMessage());
    } finally {
      if (readyFile != null) {
        try {
          Files.deleteIfExists(readyFile);
        } catch (IOException error) {
          Log.w("StrongholdNode", "Unable to remove startup file", error);
        }
      }
    }
  }
}
