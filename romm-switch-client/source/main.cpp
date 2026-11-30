// RomM Switch Client: browse a RomM server's library on the Switch and download ROMs to the SD card.
//
// main() only wires the pieces together. The app's state and logic live in source/app/
// (App plus one file per area), drawing lives in source/ui/, and startup.cpp brings the console
// services and SDL up and down.

#include "romm/app/app.hpp"
#include "romm/app/account_flow.hpp"
#include "romm/app/input_router.hpp"
#include "romm/app/startup.hpp"
#include "romm/ui/render.hpp"

#include <switch.h>

namespace {

uint64_t millisecondsSinceBoot() {
    return armTicksToNs(armGetSystemTick()) / 1000000ULL;
}

} // namespace

int main(int argc, char** argv) {
    romm::startSystemServices();
    romm::installStagedUpdate(argc, argv);
    const bool romfsMounted = romm::mountRomfsAndLoadFont();

    romm::App app;
    app.status.appletMode = romm::launchedAsApplet();
    romm::initializeUpdaterStatus(app);
    romm::startBackgroundWorkers(app);

    romm::SdlVideo video;
    if (romm::openSdlVideo(video)) {
        app.render.covers.start();
        romm::loadConfiguration(app);

        app.lastInputMs = millisecondsSinceBoot(); // the idle timer starts at launch
        // Each frame: apply finished background work, handle input, draw.
        while (app.running && appletMainLoop()) {
            app.nowMs = millisecondsSinceBoot();
            app.viewChangedThisFrame = false;
            romm::updateAccount(app);
            romm::pollBackgroundJobs(app);
            romm::keepAwakeWhileDownloading(app);
            app.render.covers.uploadFinishedCover(video.renderer);
            romm::handlePendingInput(app);
            romm::startBurnInWhenIdle(app);
            romm::repeatHeldScroll(app, video.pad);
            romm::ui::renderFrame(video.renderer, app.status, app.downloads, app.config, app.account.snapshot(),
                                  app.render);
            romm::logEarlyFrame(app);
        }
    }

    romm::stopApp(app);
    if (app.keepingAwake) {
        romm::setKeepAwake(false);
    }
    app.render.covers.releaseTexture(); // before the renderer that owns it goes away
    romm::closeSdlVideo(video);
    if (romfsMounted) {
        romfsExit();
    }
    app.render.covers.stop();
    romm::stopSystemServices();
    return 0;
}
