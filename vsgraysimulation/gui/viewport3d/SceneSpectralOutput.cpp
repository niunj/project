#include "native_earth/ProductViewport.h"
#include "SceneSpectralOutput.h"
#include "NativeSpectralOutput.h"
#include <QCoreApplication>

namespace vsgraysim::viewport3d {
void installSceneSpectralOutput(Viewport3DView& view,const std::string& band) {
    view.setOutput(makeNativeSpectralOutput({
        view,
        [&view](QEvent* event){QCoreApplication::sendEvent(view.widget(),event);view.markActivity();},
        [&view]{view.widget()->setInteractionExtent();view.widget()->cancelPointerInteraction();},
        [&view](QWidget* output){view.showOutputWidget(output);},
        [&view]() -> earth::VoxelSceneSnapshotPtr {
            if(!view.isReady())return {};
            auto* feature=view.featureAs<VoxelSceneFeature>(VoxelSceneFeature::kId);
            return feature?feature->snapshot():nullptr;
        },
        [&view](earth::NativeEarthCamera& camera){return view.readPresentationCamera(camera);},
        [&view](const QString& backend,const QString& detail){view.publishOutputStatus(backend,detail);}
    },band));
}
}
