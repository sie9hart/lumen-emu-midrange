// SPDX-License-Identifier: GPL-2.0-or-later
package it.gssoft.lumenemu.spike;

import java.io.File;
import java.io.IOException;
import java.io.RandomAccessFile;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;

/** Finds game folders (eboot.bin + sce_sys/param.sfo) under the library folders. */
final class GameLibrary {
    /** One game folder as the library shows it. */
    static final class Game {
        final File root;
        final String titleId;
        final String title;
        final String version;
        final File icon;

        Game(File root, String titleId, String title, String version) {
            this.root = root;
            this.titleId = titleId;
            this.title = title;
            this.version = version;
            File png = new File(root, "sce_sys/icon0.png");
            this.icon = png.isFile() ? png : null;
            File background = new File(root, "sce_sys/pic1.png");
            if (!background.isFile()) {
                background = new File(root, "sce_sys/pic0.png");
            }
            this.art = background.isFile() ? background : null;
        }

        /** Full-screen background art (pic1, else pic0), or null. */
        final File art;

        /** Key for per-game settings: the title ID, or the folder when the SFO has none. */
        String key() {
            return titleId.isEmpty() ? root.getPath() : titleId;
        }
    }

    private GameLibrary() {
    }

    static boolean isGameFolder(File folder) {
        return new File(folder, "eboot.bin").isFile()
                && new File(folder, "sce_sys/param.sfo").isFile()
                // PS5 content; the host runs PS4 content only.
                && !new File(folder, "sce_sys/param.json").exists();
    }

    /** Each root itself, its children and grandchildren (dumps often nest CUSAxxxxx/CUSAxxxxx). */
    static List<Game> scan(List<File> roots) {
        List<Game> games = new ArrayList<>();
        Set<String> seen = new HashSet<>();
        for (File root : roots) {
            collect(root, 0, games, seen);
        }
        games.sort((a, b) -> a.title.compareToIgnoreCase(b.title));
        return games;
    }

    private static void collect(File folder, int depth, List<Game> games, Set<String> seen) {
        if (!folder.isDirectory()) {
            return;
        }
        if (isGameFolder(folder)) {
            String path;
            try {
                path = folder.getCanonicalPath();
            } catch (IOException error) {
                path = folder.getAbsolutePath();
            }
            if (seen.add(path)) {
                games.add(read(new File(path)));
            }
            return;
        }
        if (depth >= 2) {
            return;
        }
        File[] children = folder.listFiles(File::isDirectory);
        if (children == null) {
            return;
        }
        for (File child : children) {
            if (!child.getName().startsWith(".")) {
                collect(child, depth + 1, games, seen);
            }
        }
    }

    static Game read(File root) {
        Map<String, String> sfo = readSfo(new File(root, "sce_sys/param.sfo"));
        String titleId = sfo.getOrDefault("TITLE_ID", "");
        String title = sfo.getOrDefault("TITLE", "");
        if (title.isEmpty()) {
            title = titleId.isEmpty() ? root.getName() : titleId;
        }
        String version = sfo.getOrDefault("APP_VER", sfo.getOrDefault("VERSION", ""));
        return new Game(root, titleId, title, version);
    }

    /**
     * PARAM.SFO: header (magic "\0PSF", version, key table offset, data table offset, entry
     * count), then 16-byte entries (key offset u16, format u16, length u32, max length u32,
     * data offset u32). Format 0x0204 is UTF-8 text, 0x0404 a u32.
     */
    static Map<String, String> readSfo(File file) {
        Map<String, String> values = new HashMap<>();
        byte[] bytes;
        try (RandomAccessFile in = new RandomAccessFile(file, "r")) {
            long length = in.length();
            if (length < 20 || length > (1 << 20)) {
                return values;
            }
            bytes = new byte[(int) length];
            in.readFully(bytes);
        } catch (IOException error) {
            return values;
        }
        ByteBuffer buffer = ByteBuffer.wrap(bytes).order(ByteOrder.LITTLE_ENDIAN);
        if (buffer.getInt(0) != 0x46535000) {
            return values;
        }
        int keyTable = buffer.getInt(8);
        int dataTable = buffer.getInt(12);
        int count = buffer.getInt(16);
        for (int i = 0; i < count; i++) {
            int entry = 20 + i * 16;
            if (entry + 16 > bytes.length) {
                break;
            }
            int keyOffset = buffer.getShort(entry) & 0xFFFF;
            int format = buffer.getShort(entry + 2) & 0xFFFF;
            int size = buffer.getInt(entry + 4);
            int dataOffset = buffer.getInt(entry + 12);
            String key = cString(bytes, keyTable + keyOffset, bytes.length);
            int data = dataTable + dataOffset;
            if (key == null || data < 0 || size < 0 || data + size > bytes.length) {
                continue;
            }
            if (format == 0x0404 && size >= 4) {
                values.put(key, Integer.toUnsignedString(buffer.getInt(data)));
            } else if (format == 0x0204 || format == 0x0004) {
                String text = cString(bytes, data, data + size);
                if (text != null) {
                    values.put(key, text.trim());
                }
            }
        }
        return values;
    }

    private static String cString(byte[] bytes, int start, int limit) {
        if (start < 0 || start >= bytes.length) {
            return null;
        }
        int end = start;
        while (end < limit && end < bytes.length && bytes[end] != 0) {
            end++;
        }
        return new String(bytes, start, end - start, StandardCharsets.UTF_8);
    }
}
