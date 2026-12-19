#include "QtNativeVoxelOutput.h"
#include "AircraftCockpitFeature.h"
#include "EarthView.h"
#include "NativeViewEnvironment.h"
#include "ReferenceGridFeature.h"
#include "TrailFeature.h"
#include "TrajectoryFeature.h"
#include "Viewport3DOutput.h"
#include "Viewport3DView.h"
#include "ViewportKit.h"
#include "VoxelSceneFeature.h"
#include "NativeViewportOutput.h"
#include "CommonFeatures.h"
#include "ImGuiToolbarFeature.h"
#include <QGuiApplication>

namespace vsgraysim::viewport3d {
namespace {
    static bool requiresCompatibility(const VoxelSceneFeature& feature,const earth::VoxelSceneSnapshotPtr& snapshot,bool typedCockpit) {
        if(!typedCockpit&&feature.cockpitOwnshipHidden())return true;
        // The existing M1A2 rig consumes animation channels outside the
        // surface snapshot. Until its joints are published natively, keep
        // this frame on the output that can draw the authoritative pose.
        if(!snapshot||!feature.presentation().is_array())return false;
        return std::any_of(feature.presentation().begin(),feature.presentation().end(),[&](const auto& sample) {
            if(!sample.is_object()||!sample.contains("presentation"))return false;
            const auto& state=sample.at("presentation");
            return state.is_object()&&state.contains("model")&&state.at("model")=="m1a2"&&
                state.contains("tick")&&state.at("tick")==snapshot->tick&&
                state.contains("content_revision")&&state.at("content_revision")==snapshot->contentRevision;
        });
    }


bool supported(Viewport3DView& view) {
    auto* cockpit=view.featureAs<AircraftCockpitFeature>(AircraftCockpitFeature::kId);
    auto* voxel=view.featureAs<VoxelSceneFeature>(VoxelSceneFeature::kId);
    return (!cockpit||!cockpit->requiresCompatibilityPresentation())&&
           (!voxel||!requiresCompatibility(*voxel,voxel->snapshot(),cockpit!=nullptr));
}

NativeViewportInputs gather(Viewport3DView& view,bool globeOnly) {
    NativeViewportInputs inputs;
    const auto* voxel=view.featureAs<VoxelSceneFeature>(VoxelSceneFeature::kId);
    const auto* earthView=view.featureAs<EarthView>(EarthView::kId);
    inputs.supported=supported(view);
    inputs.awaitingWorld=(!voxel&&!earthView)||(voxel&&voxel->enabled()&&inputs.supported);
    if(voxel&&voxel->enabled())inputs.snapshot=voxel->snapshot();
    if(earthView) {
        inputs.anchor=earthView->anchor();
        inputs.includeGlobalContext=earthView->showsSceneContext();
    }
    if(!globeOnly) {
        auto& overlays=inputs.overlays;
        if(const auto* grid=view.featureAs<ReferenceGridFeature>(ReferenceGridFeature::kId);grid&&grid->enabled()) {
            const auto settings=grid->saveState();
            overlays.referenceGrid=settings.value("show",true);
            overlays.majorStepM=settings.value("major_step",100.f);
            overlays.minorStepM=settings.value("minor_step",10.f);
        }
        if(auto* tracks=view.featureAs<TrajectoryFeature>(TrajectoryFeature::kId);tracks&&tracks->enabled()) {
            overlays.poseTracks=true;
            inputs.tracksRevision=tracks->nativeRevision();
            inputs.appendTracks=[tracks](auto& output){tracks->appendNativeLines(output.overlayLines);};
        }
        if(auto* trail=view.featureAs<TrailFeature>(TrailFeature::kId))overlays.observedTracks=trail->enabled();
    }
    if(auto* cockpit=view.featureAs<AircraftCockpitFeature>(AircraftCockpitFeature::kId)) {
        inputs.cockpitRevision=cockpit->nativePresentationRevision();
        inputs.appendCockpit=[cockpit](auto& scene,auto& output,auto w,auto h){cockpit->appendNativePresentation(scene,output,w,h);};
    }
    return inputs;
}
}

void installNativeVoxelOutput(Viewport3DView& viewport,bool globeOnly) {
    if(qEnvironmentVariable("VSGRAYSIM_NATIVE_QT_VIEW")==QStringLiteral("0")||
       qEnvironmentVariableIsSet("VSGRAYSIM_NO_VIEWPORT")||
       qEnvironmentVariableIsSet("VSGRAYSIM_INPROCESS_REFERENCE")||
       QGuiApplication::platformName()==QStringLiteral("offscreen"))return;
    viewport.setOutput(makeNativeViewportOutput({
        viewport,
        [&]{viewport.markActivity();},
        [&](int key){return viewport.handleNavigationShortcut(key);},
        [&](QEvent& event,QWindow& window){return viewport.dispatchViewportInput(event,window);},
        [&](bool reset){viewport.cancelViewportInput(reset);},
        [&](QSize size){viewport.setViewportInputSize(size);},
        [&](QWidget* output){viewport.showOutputWidget(output);},
        [&](const QString& backend,const QString& detail){viewport.publishOutputStatus(backend,detail);},
        [&]{return viewport.isReady();},
        [&]{return supported(viewport);},
        [&,globeOnly]{return gather(viewport,globeOnly);},
        [&](earth::NativeEarthCamera& camera){
            auto* cockpit=viewport.featureAs<AircraftCockpitFeature>(AircraftCockpitFeature::kId);
            return (cockpit&&cockpit->readNativeCamera(camera))||viewport.readPresentationCamera(camera);
        },
        [&]{return viewport.feature(ImGuiToolbarFeature::kId)||viewport.feature(AxisGizmoFeature::kId);},
        [&]{
            if(auto* axis=viewport.featureAs<AxisGizmoFeature>(AxisGizmoFeature::kId))axis->drawNative();
            auto* toolbar=viewport.featureAs<ImGuiToolbarFeature>(ImGuiToolbarFeature::kId);
            const auto bounds=toolbar?toolbar->draw():QRectF{};
            viewport.setProperty("nativeGridControl",toolbar?toolbar->gridControl():QRectF{});
            return bounds;
        },
        gui::ViewportKit::resolveAssetPath("fonts/NotoSansCJKSC.ttf")
    },globeOnly));
}
}
