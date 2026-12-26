package io.github.sganggs.stronghold.android;

import android.app.Activity;
import android.content.ComponentName;
import android.content.Intent;
import android.content.ServiceConnection;
import android.graphics.Color;
import android.graphics.Insets;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.Message;
import android.os.Messenger;
import android.os.RemoteException;
import android.text.InputType;
import android.util.Log;
import android.view.Gravity;
import android.view.RoundedCorner;
import android.view.View;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputMethodManager;
import android.webkit.ServiceWorkerClient;
import android.webkit.ServiceWorkerController;
import android.webkit.ValueCallback;
import android.webkit.WebChromeClient;
import android.webkit.WebResourceError;
import android.webkit.WebResourceRequest;
import android.webkit.WebResourceResponse;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import android.widget.Button;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.IOException;
import java.net.URI;
import java.net.URISyntaxException;
import java.util.Locale;

public final class MainActivity extends Activity {
  private static final int PICK_FILES = 1;
  private static final int MATCH = FrameLayout.LayoutParams.MATCH_PARENT;
  private static final int WRAP = FrameLayout.LayoutParams.WRAP_CONTENT;
  private static final int BACKGROUND = Color.rgb(15, 23, 28);
  private static final int TEXT = Color.rgb(236, 239, 241);

  private FrameLayout content;
  private TextView messageView;
  private Button soloButton;
  private WebView gameView;
  private ValueCallback<Uri[]> fileCallback;
  private boolean bound;
  private boolean waitingForLocal;
  private boolean playingLocal;
  private volatile OnlineGame onlineGame;

  private static final class OnlineGame {
    final String serverOrigin;
    final OnlineAssets assets;

    OnlineGame(URI server, OnlineAssets assets) {
      this.serverOrigin = origin(server);
      this.assets = assets;
    }

    WebResourceResponse intercept(WebResourceRequest request) {
      try {
        if (serverOrigin.equals(origin(serverUri(request.getUrl().toString())))) return assets.intercept(request);
      } catch (URISyntaxException ignored) {}
      return null;
    }
  }

  private final Messenger localReplies =
      new Messenger(new Handler(Looper.getMainLooper(), this::receiveLocalStatus));
  private final ServiceConnection localConnection = new ServiceConnection() {
    @Override public void onServiceConnected(ComponentName name, IBinder service) {
      Message start = Message.obtain(null, LocalGameService.START);
      start.replyTo = localReplies;
      try {
        new Messenger(service).send(start);
      } catch (RemoteException error) {
        localFailure(getString(R.string.local_stopped));
      }
    }

    @Override public void onServiceDisconnected(ComponentName name) {
      if (playingLocal || waitingForLocal) localFailure(getString(R.string.local_stopped));
    }

    @Override public void onBindingDied(ComponentName name) {
      if (playingLocal || waitingForLocal) localFailure(getString(R.string.local_stopped));
    }
  };

  @Override public void onCreate(Bundle state) {
    super.onCreate(state);
    ServiceWorkerController.getInstance().setServiceWorkerClient(new ServiceWorkerClient() {
      @Override public WebResourceResponse shouldInterceptRequest(WebResourceRequest request) {
        OnlineGame game = onlineGame;
        return game == null ? null : game.intercept(request);
      }
    });
    WindowManager.LayoutParams params = getWindow().getAttributes();
    params.layoutInDisplayCutoutMode = Build.VERSION.SDK_INT >= 30
        ? WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS
        : WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
    getWindow().setAttributes(params);
    getWindow().setBackgroundDrawableResource(android.R.color.black);
    getWindow().setStatusBarColor(Color.BLACK);
    getWindow().setNavigationBarColor(Color.BLACK);
    if (Build.VERSION.SDK_INT >= 30) getWindow().setDecorFitsSystemWindows(false);

    FrameLayout root = new FrameLayout(this);
    root.setBackgroundColor(Color.BLACK);
    root.setFocusableInTouchMode(true);
    content = new FrameLayout(this);
    content.setBackgroundColor(BACKGROUND);
    FrameLayout.LayoutParams frame = new FrameLayout.LayoutParams(MATCH, MATCH);
    frame.setMargins(dp(24), 0, dp(24), 0);
    root.addView(content, frame);
    root.setOnApplyWindowInsetsListener((view, insets) -> applySafeArea(insets));
    setContentView(root);
    hideSystemBars();
    showHome(null);
  }

  private int dp(int value) {
    return Math.round(value * getResources().getDisplayMetrics().density);
  }

  private WindowInsets applySafeArea(WindowInsets insets) {
    int left = insets.getSystemWindowInsetLeft();
    int right = insets.getSystemWindowInsetRight();
    int top = insets.getSystemWindowInsetTop();
    int bottom = insets.getSystemWindowInsetBottom();
    if (Build.VERSION.SDK_INT >= 30) {
      var bars = insets.getInsets(WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());
      left = bars.left;
      right = bars.right;
      top = bars.top;
      bottom = bars.bottom;
    }
    var cutout = insets.getDisplayCutout();
    if (cutout != null) {
      left = Math.max(left, cutout.getSafeInsetLeft());
      right = Math.max(right, cutout.getSafeInsetRight());
      top = Math.max(top, cutout.getSafeInsetTop());
      bottom = Math.max(bottom, cutout.getSafeInsetBottom());
    }
    int side = Math.max(dp(24), Math.max(left, right));
    if (Build.VERSION.SDK_INT >= 31) {
      for (int position = RoundedCorner.POSITION_TOP_LEFT; position <= RoundedCorner.POSITION_BOTTOM_LEFT; position++) {
        RoundedCorner corner = insets.getRoundedCorner(position);
        if (corner != null) side = Math.max(side, corner.getRadius());
      }
    }
    FrameLayout.LayoutParams frame = (FrameLayout.LayoutParams) content.getLayoutParams();
    if (frame.leftMargin != side || frame.topMargin != top || frame.bottomMargin != bottom) {
      frame.setMargins(side, top, side, bottom);
      content.setLayoutParams(frame);
    }
    if (Build.VERSION.SDK_INT >= 30) {
      return new WindowInsets.Builder(insets)
          .setDisplayCutout(null)
          .setInsets(WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout(), Insets.NONE)
          .build();
    }
    if (Build.VERSION.SDK_INT >= 29) return insets.inset(side, top, side, bottom);
    return insets.consumeDisplayCutout().consumeSystemWindowInsets();
  }

  @Override public void onWindowFocusChanged(boolean focused) {
    super.onWindowFocusChanged(focused);
    if (focused) hideSystemBars();
  }

  private void hideSystemBars() {
    if (Build.VERSION.SDK_INT >= 30) {
      WindowInsetsController bars = getWindow().getInsetsController();
      if (bars != null) {
        bars.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
        bars.hide(WindowInsets.Type.systemBars());
      }
    } else {
      getWindow().getDecorView().setSystemUiVisibility(
          View.SYSTEM_UI_FLAG_LAYOUT_STABLE | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
          | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_FULLSCREEN
          | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY);
    }
  }

  private void showHome(String message) {
    releaseWebView();
    ScrollView scroll = new ScrollView(this);
    scroll.setFillViewport(true);
    LinearLayout panel = new LinearLayout(this);
    panel.setOrientation(LinearLayout.VERTICAL);
    panel.setGravity(Gravity.CENTER_VERTICAL);
    panel.setPadding(dp(16), dp(16), dp(16), dp(16));
    int width = Math.min(dp(520), getResources().getDisplayMetrics().widthPixels - dp(96));
    scroll.addView(panel, new FrameLayout.LayoutParams(width, WRAP, Gravity.CENTER_HORIZONTAL));

    TextView title = new TextView(this);
    title.setText(R.string.app_name);
    title.setTextSize(32);
    title.setTextColor(TEXT);
    panel.addView(title);

    soloButton = new Button(this);
    soloButton.setText(R.string.solo);
    soloButton.setOnClickListener(view -> openLocal());
    panel.addView(soloButton, new LinearLayout.LayoutParams(MATCH, WRAP));

    EditText address = new EditText(this);
    address.setSingleLine(true);
    address.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI);
    address.setImeOptions(EditorInfo.IME_ACTION_GO | EditorInfo.IME_FLAG_NO_EXTRACT_UI);
    address.setHint(R.string.server_address);
    address.setText(getPreferences(MODE_PRIVATE).getString("server", ""));
    panel.addView(address, new LinearLayout.LayoutParams(MATCH, WRAP));

    Button connect = new Button(this);
    connect.setText(R.string.connect);
    connect.setOnClickListener(view -> {
      if (!connect.isEnabled()) return;
      try {
        URI url = serverUri(address.getText().toString().trim());
        getSystemService(InputMethodManager.class).hideSoftInputFromWindow(address.getWindowToken(), 0);
        getPreferences(MODE_PRIVATE).edit().putString("server", url.toString()).apply();
        waitingForLocal = false;
        stopLocal();
        connect.setEnabled(false);
        soloButton.setEnabled(false);
        messageView.setText(R.string.preparing_online);
        openOnline(url);
      } catch (URISyntaxException error) {
        address.setError(getString(R.string.invalid_address));
      }
    });
    address.setOnEditorActionListener((view, action, event) ->
        action == EditorInfo.IME_ACTION_GO && connect.performClick());
    panel.addView(connect, new LinearLayout.LayoutParams(MATCH, WRAP));

    messageView = new TextView(this);
    messageView.setTextColor(TEXT);
    messageView.setText(message);
    panel.addView(messageView, new LinearLayout.LayoutParams(MATCH, WRAP));
    content.removeAllViews();
    content.addView(scroll, new FrameLayout.LayoutParams(MATCH, MATCH));
    ((View) content.getParent()).requestFocus();
  }

  private static URI serverUri(String address) throws URISyntaxException {
    URI url = new URI(address);
    String scheme = url.getScheme();
    if (!"https".equalsIgnoreCase(scheme) && !"http".equalsIgnoreCase(scheme)
        || url.getHost() == null || url.getRawUserInfo() != null || url.getPort() > 65535 || url.getPort() == 0) {
      throw new URISyntaxException(address, "Invalid server address");
    }
    return url;
  }

  private static String origin(URI url) {
    String scheme = url.getScheme().toLowerCase(Locale.ROOT);
    int port = url.getPort() == -1 ? ("https".equals(scheme) ? 443 : 80) : url.getPort();
    return scheme + "://" + url.getHost().toLowerCase(Locale.ROOT) + ":" + port;
  }

  private void openLocal() {
    waitingForLocal = true;
    soloButton.setEnabled(false);
    messageView.setText(R.string.launching);
    bound = bindService(new Intent(this, LocalGameService.class), localConnection, BIND_AUTO_CREATE);
    if (!bound) localFailure(getString(R.string.local_stopped));
  }

  private void openOnline(URI url) {
    new Thread(() -> {
      OnlineAssets assets = null;
      try {
        assets = OnlineAssets.load(getApplicationContext());
      } catch (IOException error) {
        Log.w("StrongholdAssets", "Unable to load bundled online assets", error);
      }
      OnlineGame game = assets == null ? null : new OnlineGame(url, assets);
      runOnUiThread(() -> {
        if (!isFinishing() && !isDestroyed()) openGame(url, false, game);
      });
    }, "Prepare online assets").start();
  }

  private boolean receiveLocalStatus(Message message) {
    if (message.what == LocalGameService.READY) {
      if (waitingForLocal) {
        waitingForLocal = false;
        int port = message.getData().getInt(LocalGameService.PORT);
        openGame(URI.create("http://127.0.0.1:" + port + "/"), true, null);
      }
      return true;
    }
    if (message.what == LocalGameService.ERROR) {
      if (waitingForLocal || playingLocal) {
        localFailure(getString(R.string.local_failed, message.getData().getString(LocalGameService.MESSAGE, "")));
      }
      return true;
    }
    return false;
  }

  private void localFailure(String message) {
    waitingForLocal = false;
    stopLocal();
    showHome(message);
  }

  private void stopLocal() {
    playingLocal = false;
    if (bound) {
      unbindService(localConnection);
      bound = false;
    }
  }

  private void openGame(URI url, boolean local, OnlineGame game) {
    releaseWebView();
    playingLocal = local;
    onlineGame = game;
    String serverOrigin = origin(url);
    gameView = new WebView(this);
    gameView.setBackgroundColor(BACKGROUND);
    var settings = gameView.getSettings();
    settings.setJavaScriptEnabled(true);
    settings.setDomStorageEnabled(true);
    settings.setAllowFileAccess(false);
    settings.setAllowContentAccess(false);
    gameView.setWebViewClient(new WebViewClient() {
      @Override public WebResourceResponse shouldInterceptRequest(WebView view, WebResourceRequest request) {
        return game == null ? null : game.intercept(request);
      }

      @Override public boolean shouldOverrideUrlLoading(WebView view, WebResourceRequest request) {
        if (!request.isForMainFrame()) return false;
        try {
          return !serverOrigin.equals(origin(serverUri(request.getUrl().toString())));
        } catch (URISyntaxException error) {
          return true;
        }
      }

      @Override public void onReceivedError(WebView view, WebResourceRequest request, WebResourceError error) {
        if (view == gameView && request.isForMainFrame()) {
          view.post(() -> {
            if (view != gameView) return;
            stopLocal();
            showHome(getString(R.string.page_failed, error.getDescription()));
          });
        }
      }
    });
    gameView.setWebChromeClient(new WebChromeClient() {
      @Override public boolean onShowFileChooser(WebView view, ValueCallback<Uri[]> callback, FileChooserParams params) {
        clearFileCallback();
        fileCallback = callback;
        try {
          startActivityForResult(params.createIntent(), PICK_FILES);
        } catch (android.content.ActivityNotFoundException error) {
          clearFileCallback();
        }
        return true;
      }
    });
    if ((getApplicationInfo().flags & android.content.pm.ApplicationInfo.FLAG_DEBUGGABLE) != 0) {
      WebView.setWebContentsDebuggingEnabled(true);
    }
    content.removeAllViews();
    soloButton = null;
    messageView = null;
    content.addView(gameView, new FrameLayout.LayoutParams(MATCH, MATCH));
    gameView.loadUrl(url.toString());
    hideSystemBars();
  }

  @Override protected void onActivityResult(int request, int result, Intent data) {
    super.onActivityResult(request, result, data);
    if (request == PICK_FILES && fileCallback != null) {
      ValueCallback<Uri[]> callback = fileCallback;
      fileCallback = null;
      callback.onReceiveValue(WebChromeClient.FileChooserParams.parseResult(result, data));
    }
  }

  private void clearFileCallback() {
    if (fileCallback == null) return;
    ValueCallback<Uri[]> callback = fileCallback;
    fileCallback = null;
    callback.onReceiveValue(null);
  }

  private void releaseWebView() {
    onlineGame = null;
    clearFileCallback();
    if (gameView == null) return;
    content.removeView(gameView);
    gameView.destroy();
    gameView = null;
  }

  @Override public void onBackPressed() {
    if (gameView != null) {
      gameView.evaluateJavascript(
          "(document.activeElement || document).dispatchEvent(new KeyboardEvent('keydown', "
              + "{key: 'Escape', code: 'Escape', bubbles: true, cancelable: true, composed: true}));",
          null);
      return;
    }
    if (waitingForLocal) {
      waitingForLocal = false;
      stopLocal();
      showHome(null);
    } else {
      super.onBackPressed();
    }
  }

  @Override protected void onDestroy() {
    releaseWebView();
    stopLocal();
    ServiceWorkerController.getInstance().setServiceWorkerClient(null);
    super.onDestroy();
  }
}
