    private static void sendVirtualMenuTap() {
        try {
            queueAsl(new Runnable() {
                public void run() {
                    de.vw.mib.asl.internal.system.SystemServices services =
                            de.vw.mib.asl.internal.impl.system.SystemServicesProvider.getSystemServices();
                    Object target = services.getGenericEvents().getEventDispatcher().getTarget(5601);
                    if (!(target instanceof org.dsi.ifc.keypanel.DSIKeyPanelListener)) {
                        System.out.println("MST2-KEY: stock KeyPanel target unavailable for virtual tap");
                        return;
                    }
                    org.dsi.ifc.keypanel.DSIKeyPanelListener panel =
                            (org.dsi.ifc.keypanel.DSIKeyPanelListener) target;
                    int time = (int) System.currentTimeMillis();
                    panel.updateKey2(13, 78, 1, time, 1);
                    panel.updateKey2(13, 78, 0, time, 1);
                    System.out.print("MST2-KEY: virtual Menu tap thread=");
                    System.out.println(Thread.currentThread().getName());
                }
            });
        } catch (Exception error) {
            System.out.print("MST2-KEY: virtual tap queue failed ");
            System.out.println(error.toString());
        }
    }
