/*
 * Xbox UWP applet bootstrap for legacy Minecraft versions.
 * Keeps Fabric Loader's desktop AppletFrame path unchanged unless explicitly enabled.
 */
package net.fabricmc.loader.impl.game.minecraft.applet;

import java.io.File;
import net.fabricmc.loader.impl.util.Arguments;

public final class AppletMain implements Runnable {
    final String[] args;

    private AppletMain(String[] args) {
        this.args = args;
    }

    public static File hookGameDir(File file) {
        File proposed = AppletLauncher.gameDir;
        return proposed != null ? proposed : file;
    }

    public static void main(String[] args) {
        if (Boolean.getBoolean("banditvault.awt.skipAppletFrame")) {
            new AppletMain(args).run();
        } else {
            java.awt.EventQueue.invokeLater(new AppletMain(args));
        }
    }

    @Override
    public void run() {
        if (!Boolean.getBoolean("banditvault.awt.skipAppletFrame")) {
            AppletFrame frame = new AppletFrame("Minecraft", null);
            frame.launch(args);
            return;
        }

        Arguments arguments = new Arguments();
        arguments.parse(args);

        String username = arguments.getOrDefault("username", "Player");
        String sessionId;
        if (arguments.containsKey("session")) {
            sessionId = arguments.get("session");
        } else if (arguments.getExtraArgs().size() == 2) {
            username = arguments.getExtraArgs().get(0);
            sessionId = arguments.getExtraArgs().get(1);
        } else {
            sessionId = "";
        }

        File instance = new File(arguments.getOrDefault("gameDir", "."));
        String targetDir = System.getProperty("minecraft.applet.TargetDirectory");
        if (targetDir == null) {
            System.setProperty("minecraft.applet.TargetDirectory", instance.toString());
        } else {
            instance = new File(targetDir);
        }

        System.setProperty("minecraft.applet.WrapperClass", AppletLauncher.class.getName());

        boolean doConnect = arguments.containsKey("server") && arguments.containsKey("port");
        String host = doConnect ? arguments.get("server") : "";
        String port = doConnect ? arguments.get("port") : "";
        boolean fullscreen = arguments.getExtraArgs().contains("--fullscreen");
        boolean demo = arguments.getExtraArgs().contains("--demo");
        int width = Integer.parseInt(arguments.getOrDefault("width", "854"));
        int height = Integer.parseInt(arguments.getOrDefault("height", "480"));

        // AppletLauncher and MinecraftApplet remain available for old game code,
        // but no java.awt.Frame/Window is constructed in the UWP AppContainer.
        AppletLauncher applet = new AppletLauncher(
            instance, username, sessionId, host, port, doConnect, fullscreen, demo
        );
        for (String key : arguments.keys()) {
            applet.getParams().put("fabric.arguments." + key, arguments.get(key));
        }
        applet.setSize(width, height);
        applet.init();
        applet.start();
    }
}
