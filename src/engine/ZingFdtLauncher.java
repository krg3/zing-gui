// Compile with javac --release 8 -g:none ZingFdtLauncher.java.
final class ZingFdtLauncher {
    public static void main(String[] args) throws Exception {
        System.setErr(System.out);
        Class<?> fdt = Class.forName("lia.util.net.copy.FDTMain");
        if (args.length == 1 && args[0].equals("--zing-check")) {
            System.out.println("ZING_FDT_LOCAL_READY");
            return;
        }
        fdt.getMethod("main", String[].class).invoke(null, (Object) args);
    }
}
