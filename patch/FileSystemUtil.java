/*
 * Xbox UWP-compatible FileSystemUtil.
 * Preserves the legacy boolean overloads used by older Fabric Loader releases
 * and the AccessMode API introduced by Fabric Loader 0.20.x.
 * Based on Fabric Loader's Apache-2.0-licensed implementation.
 */
package net.fabricmc.loader.impl.util;

import java.io.IOException;
import java.net.URI;
import java.nio.file.FileSystem;
import java.nio.file.FileSystemAlreadyExistsException;
import java.nio.file.FileSystemNotFoundException;
import java.nio.file.FileSystems;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.util.Collections;
import java.util.HashMap;
import java.util.Map;

public final class FileSystemUtil {
    public static class FileSystemDelegate implements AutoCloseable {
        private final FileSystem fileSystem;
        private final boolean owner;

        public FileSystemDelegate(FileSystem fileSystem, boolean owner) {
            this.fileSystem = fileSystem;
            this.owner = owner;
        }

        public FileSystem get() {
            return fileSystem;
        }

        @Override
        public void close() throws IOException {
            if (owner) fileSystem.close();
        }
    }

    public enum AccessMode {
        READ_ONLY("accessMode", "readOnly"),
        READ_WRITE(),
        READ_WRITE_CREATE("create", "true");

        final Map<String, String> fsArgs;

        AccessMode(String... args) {
            if (args.length == 0) {
                fsArgs = Collections.emptyMap();
            } else {
                Map<String, String> values = new HashMap<>(args.length / 2);
                for (int i = 0; i < args.length; i += 2) {
                    values.put(args[i], args[i + 1]);
                }
                fsArgs = Collections.unmodifiableMap(values);
            }
        }
    }

    private FileSystemUtil() {
    }

    // Fabric Loader <= 0.19.x binary contract.
    public static FileSystemDelegate getJarFileSystem(Path path, boolean create) throws IOException {
        return openPath(path, create ? Collections.singletonMap("create", "true") : Collections.emptyMap());
    }

    // Fabric Loader 0.20.x binary contract.
    public static FileSystemDelegate getJarFileSystem(Path path, AccessMode accessMode) throws IOException {
        if (accessMode == null) throw new NullPointerException("accessMode");
        return openPath(path, accessMode.fsArgs);
    }

    // Fabric Loader <= 0.19.x binary contract.
    public static FileSystemDelegate getJarFileSystem(URI uri, boolean create) throws IOException {
        return getJarFileSystem(uri, create ? AccessMode.READ_WRITE_CREATE : AccessMode.READ_WRITE);
    }

    // Fabric Loader 0.20.x binary contract. Avoid URI-based ZipFS opening because
    // the UWP sandbox's ZipFS provider resolves the archive through toRealPath().
    public static FileSystemDelegate getJarFileSystem(URI uri, AccessMode accessMode) throws IOException {
        if (uri == null) throw new NullPointerException("uri");
        if (accessMode == null) throw new NullPointerException("accessMode");
        try {
            String raw = uri.getRawSchemeSpecificPart();
            if ("jar".equalsIgnoreCase(uri.getScheme()) && raw != null) {
                int separator = raw.indexOf("!/");
                if (separator >= 0) raw = raw.substring(0, separator);
                URI fileUri = URI.create(raw);
                return getJarFileSystem(Paths.get(fileUri), accessMode);
            }
            return getJarFileSystem(Paths.get(uri), accessMode);
        } catch (IllegalArgumentException | java.nio.file.FileSystemNotFoundException ex) {
            throw new IOException("Error accessing " + uri + ": " + ex, ex);
        }
    }

    private static FileSystemDelegate openPath(Path path, Map<String, String> options) throws IOException {
        try {
            FileSystem fs = FileSystems.newFileSystem(path, options);
            return new FileSystemDelegate(fs, true);
        } catch (FileSystemAlreadyExistsException alreadyOpen) {
            URI jarUri = URI.create("jar:" + path.toUri());
            try {
                return new FileSystemDelegate(FileSystems.getFileSystem(jarUri), false);
            } catch (FileSystemNotFoundException missing) {
                throw new IOException("Error accessing " + path + ": " + missing, missing);
            }
        } catch (IOException | RuntimeException ex) {
            throw new IOException("Error accessing " + path + ": " + ex, ex);
        }
    }
}
