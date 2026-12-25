package io.github.sganggs.stronghold.android;

import android.content.Context;
import android.util.Log;

import java.io.BufferedInputStream;
import java.io.BufferedReader;
import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.nio.channels.FileChannel;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;
import java.nio.file.StandardOpenOption;
import java.util.Comparator;
import java.util.stream.Collectors;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

final class BundledGame {
  private BundledGame() {}

  static synchronized Path prepare(Context context) throws IOException {
    var assets = context.getAssets();
    String version;
    try (var input = new BufferedReader(new InputStreamReader(assets.open("game.id"), StandardCharsets.US_ASCII))) {
      version = input.readLine();
    }
    if (version == null || !version.matches("[0-9a-f]{64}")) throw new IOException("Invalid game package ID");

    Path storage = Files.createDirectories(context.getNoBackupFilesDir().toPath().resolve("game"));
    Path runtime = storage.resolve(version);
    try (var channel = FileChannel.open(storage.resolve("install.lock"), StandardOpenOption.CREATE, StandardOpenOption.WRITE);
        var lock = channel.lock()) {
      if (Files.isDirectory(runtime)) return runtime;
      Path staged = Files.createTempDirectory(storage, "install-");
      try {
        try (InputStream core = assets.open("game.zip")) {
          extract(core, staged);
        }
        for (String name : assets.list("")) {
          if (name.matches("game-[0-9]+\\.zip")) {
            try (InputStream part = assets.open(name)) {
              extract(part, staged);
            }
          }
        }
        if (!Files.isRegularFile(staged.resolve("Stronghold-Protocol/server/index.js"))) {
          throw new IOException("Missing game package entry point");
        }
        try (InputStream boot = assets.open("stronghold-android.mjs")) {
          Files.copy(boot, staged.resolve("stronghold-android.mjs"));
        }
        Files.move(staged, runtime, StandardCopyOption.ATOMIC_MOVE);
      } finally {
        removeTree(staged);
      }

      try (var children = Files.list(storage)) {
        for (Path child : children.collect(Collectors.toList())) {
          String name = child.getFileName().toString();
          if (!child.equals(runtime) && name.matches("[0-9a-f]{64}|install-[0-9]+")) removeTree(child);
        }
      }
      return runtime;
    }
  }

  private static void extract(InputStream input, Path staged) throws IOException {
    try (ZipInputStream zip = new ZipInputStream(new BufferedInputStream(input))) {
      ZipEntry entry;
      while ((entry = zip.getNextEntry()) != null) {
        Path target = staged.resolve(entry.getName()).normalize();
        if (!target.startsWith(staged)) throw new IOException("Invalid game package path");
        if (entry.isDirectory()) {
          Files.createDirectories(target);
        } else {
          Files.createDirectories(target.getParent());
          Files.copy(zip, target);
        }
      }
    }
  }

  private static void removeTree(Path root) {
    if (!Files.exists(root)) return;
    try (var paths = Files.walk(root)) {
      for (Path path : paths.sorted(Comparator.reverseOrder()).collect(Collectors.toList())) Files.deleteIfExists(path);
    } catch (IOException error) {
      Log.w("StrongholdPackage", "Unable to remove old game package", error);
    }
  }
}
