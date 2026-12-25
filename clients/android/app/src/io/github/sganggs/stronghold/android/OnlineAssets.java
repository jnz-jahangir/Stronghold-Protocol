package io.github.sganggs.stronghold.android;

import android.content.Context;
import android.webkit.WebResourceRequest;
import android.webkit.WebResourceResponse;

import java.io.BufferedReader;
import java.io.FileInputStream;
import java.io.FilterInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.nio.charset.StandardCharsets;
import java.nio.file.Path;
import java.util.HashMap;
import java.util.Locale;
import java.util.Map;
import java.util.regex.Pattern;

final class OnlineAssets {
  private static final Pattern RANGE = Pattern.compile("bytes=(\\d*)-(\\d*)");
  private final Path root;
  private final Map<String, String[]> routes;

  private OnlineAssets(Path root, Map<String, String[]> routes) {
    this.root = root;
    this.routes = routes;
  }

  static OnlineAssets load(Context context) throws IOException {
    Map<String, String[]> routes = new HashMap<>();
    try (var input = new BufferedReader(new InputStreamReader(context.getAssets().open("online-assets.tsv"), StandardCharsets.UTF_8))) {
      String line;
      while ((line = input.readLine()) != null) {
        String[] fields = line.split("\t", 3);
        if (fields.length == 3) routes.put(fields[0], fields);
      }
    }
    if (routes.isEmpty()) return null;
    return new OnlineAssets(BundledGame.prepare(context).resolve("Stronghold-Protocol"), routes);
  }

  WebResourceResponse intercept(WebResourceRequest request) {
    if (request.isForMainFrame() || !"GET".equals(request.getMethod())) return null;
    String path = request.getUrl().getPath();
    if (path == null) return null;
    String[] entry = routes.get(path.toLowerCase(Locale.ROOT));
    if (entry == null) return null;

    String range = null;
    for (var header : request.getRequestHeaders().entrySet()) {
      String key = header.getKey().toLowerCase(Locale.ROOT);
      if (key.startsWith("if-")) return null;
      if (key.equals("range")) range = header.getValue();
    }

    FileInputStream stream = null;
    try {
      stream = new FileInputStream(root.resolve(entry[1]).toFile());
      long size = stream.getChannel().size();
      Map<String, String> headers = new HashMap<>();
      headers.put("Accept-Ranges", "bytes");
      headers.put("Cache-Control", "public, max-age=31536000, immutable");
      headers.put("X-Content-Type-Options", "nosniff");
      headers.put("X-Stronghold-Asset-Source", "apk");
      if (entry[2].startsWith("image/svg+xml")) headers.put("Content-Security-Policy", "default-src 'none'; sandbox");
      String[] type = entry[2].split("; charset=", 2);
      String encoding = type.length == 2 ? type[1] : null;
      InputStream body = stream;
      int status = 200;
      String reason = "OK";
      long length = size;
      if (range != null) {
        var match = RANGE.matcher(range.trim());
        if (!match.matches() || size == 0) return null;
        String first = match.group(1);
        String last = match.group(2);
        if (first.isEmpty() && last.isEmpty()) return null;
        long start = first.isEmpty() ? Math.max(0, size - Long.parseLong(last)) : Long.parseLong(first);
        long end = first.isEmpty() || last.isEmpty() ? size - 1 : Math.min(size - 1, Long.parseLong(last));
        if (start > end) return null;
        length = end - start + 1;
        stream.getChannel().position(start);
        body = new RangeStream(stream, length);
        headers.put("Content-Range", "bytes " + start + "-" + end + "/" + size);
        status = 206;
        reason = "Partial Content";
      }
      headers.put("Content-Length", Long.toString(length));
      WebResourceResponse response = new WebResourceResponse(type[0], encoding, status, reason, headers, body);
      stream = null;
      return response;
    } catch (IOException | NumberFormatException error) {
      return null;
    } finally {
      if (stream != null) {
        try { stream.close(); } catch (IOException ignored) {}
      }
    }
  }

  private static final class RangeStream extends FilterInputStream {
    private long remaining;

    RangeStream(InputStream input, long remaining) {
      super(input);
      this.remaining = remaining;
    }

    @Override public int read() throws IOException {
      if (remaining == 0) return -1;
      int value = in.read();
      if (value != -1) remaining--;
      return value;
    }

    @Override public int read(byte[] bytes, int offset, int length) throws IOException {
      if (length == 0) return 0;
      if (remaining == 0) return -1;
      int count = in.read(bytes, offset, (int) Math.min(length, remaining));
      if (count > 0) remaining -= count;
      return count;
    }

    @Override public long skip(long length) throws IOException {
      long count = in.skip(Math.min(Math.max(0, length), remaining));
      remaining -= count;
      return count;
    }

    @Override public int available() throws IOException {
      return (int) Math.min(in.available(), remaining);
    }
  }
}
