// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

module gpu_abi;

import cluster_math;
import common;
import descriptor_heap_layout;
import forward_oit;
import instance_data;
import particles;
import uniforms;
import gpu_push_constants;

public struct GpuAbiTypes {
    public FrameUniforms frame;
    public Light light;
    public ShadowTile shadowTile;
    public InstanceData instance;
    public GPUMeshlet meshlet;
    public Particle particle;
    public Particle3D particle3d;
    public ParticleEmitterParams emitter;
    public MeshParticleEmitterParams meshEmitter;
    public ClusterBounds bounds;
    public ClusterVolume volume;
    public DescriptorHeapPushData heap;
    public ObjectConstants objectConstants;
    public UIObjectConstants uiObjectConstants;
    public CullingConstants cullingConstants;
    public MeshParticleRenderPushConstants meshParticleRenderPush;
    public SkinningConstants skinningConstants;
    public BakePush bakePush;
    public GtaoPushConstants gtaoPush;
    public SunShadowPushConstants sunShadowPush;
    public SunShadowDenoisePushConstants sunShadowDenoisePush;
    public KawasePushConstants kawasePush;
    public ThresholdPushConstants thresholdPush;
    public BlitPushConstants blitPush;

    public FXAAPushConstants fxaaPush;
    public RcgiProbeSetupPushConstants rcgiProbeSetupPush;
    public RcgiCascadePushConstants rcgiCascadePush;
    public RcgiResolvePushConstants rcgiResolvePush;
    public VolumetricFogPushConstants volumetricFogPush;
    public VolumetricLightInjectPushConstants volumetricLightInjectPush;
    public BRDFLUTPush brdfLutPush;
    public IBLBakePush iblBakePush;
    public SMAALUTPush smaaLutPush;
    public SmaaPushConstants smaaPush;
    public HiZPushConstants hizPush;
    public ParticleRenderPushConstants particleRenderPush;
    public LinePushConstants linePush;
    public DecalPushConstants decalPush;
    public ShadowTilePush shadowTilePush;
    public MeshParticleComputePush meshParticleComputePush;
    public ComputePushConstants computePush;
    public ClusterBoundsPushConstants clusterBoundsPush;
    public ForwardResolvePushConstants forwardResolvePush;
    public TransparentNode transparentNode;
};

ConstantBuffer<GpuAbiTypes> abi;
RWStructuredBuffer<uint> sink;

[shader("compute")]
[numthreads(1, 1, 1)]
void CSMain(uint3 tid: SV_DispatchThreadID) {
    uint acc = 0;
    acc += asuint(abi.frame.camPos.x);
    acc += asuint(abi.frame.invProj[0][0]);
    acc += abi.frame.frameIndex;
    acc += uint(abi.light.type);
    acc += abi.light.shadowTileBase;
    acc += asuint(abi.shadowTile.uvOrigin.x);
    acc += asuint(abi.shadowTile.uvScale);
    acc += abi.instance.vertexCount;
    acc += abi.meshlet.vertexCount;
    acc += asuint(abi.particle.params.x);
    acc += asuint(abi.particle3d.params.x);
    acc += abi.emitter.textureIndex;
    acc += asuint(abi.meshEmitter.scaleMin);
    acc += asuint(abi.bounds.minPoint.x);
    acc += abi.volume.count;
    acc += asuint(abi.heap.passData.aoRadius);
    acc += uint(abi.heap.frameAddress);
    acc += uint(abi.heap.lightsAddress);
    acc += uint(abi.heap.instancesAddress);
    acc += uint(abi.heap.jointsAddress);
    acc += uint(abi.heap.previousJointsAddress);
    acc += uint(abi.heap.morphDeltasAddress);
    acc += abi.heap.heapIndex;
    acc += abi.objectConstants.instanceId;
    acc += abi.uiObjectConstants.albedoIdx;
    acc += uint(abi.uiObjectConstants.posAddress);
    acc += abi.cullingConstants.drawCount;
    acc += asuint(abi.cullingConstants.hizScreenSize.x);
    acc += uint(abi.meshParticleRenderPush.particleBufferAddr);
    acc += asuint(abi.meshParticleRenderPush.baseColorFactor.x);
    acc += uint(abi.skinningConstants.inPosAddr);
    acc += asuint(abi.skinningConstants.morphWeights.x);
    acc += abi.bakePush.width;
    acc += abi.gtaoPush.halfRes.x;
    acc += asuint(abi.gtaoPush.rcpFullRes.x);
    acc += asuint(abi.sunShadowPush.contactRange.x);
    acc += asuint(abi.sunShadowPush.invViewProj[0][0]);
    acc += uint(abi.sunShadowDenoisePush.stepX);
    acc += uint(abi.kawasePush.mode);
    acc += asuint(abi.thresholdPush.exposure);
    acc += asuint(abi.blitPush.colorFilter.x);
    acc += asuint(abi.blitPush.rcasSharpness);
    acc += asuint(abi.fxaaPush.rcpFrameX);
    acc += abi.rcgiProbeSetupPush.cascadeIndex;
    acc += asuint(abi.rcgiCascadePush.tMax);
    acc += asuint(abi.rcgiResolvePush.giIntensity);
    acc += asuint(abi.volumetricFogPush.density);
    acc += asuint(abi.volumetricLightInjectPush.scatteringIntensity);
    acc += abi.brdfLutPush.width;
    acc += abi.iblBakePush.sampleCount;
    acc += abi.smaaLutPush.mode;
    acc += asuint(abi.smaaPush.rtMetrics.x);
    acc += asuint(abi.hizPush.rcpSrcWidth);
    acc += abi.hizPush.reduceMin;
    acc += abi.particleRenderPush.textureIndex;
    acc += uint(abi.linePush.vertexBufferAddress);
    acc += abi.decalPush.albedoIndex;
    acc += uint(abi.shadowTilePush.viewProj[0][0]);
    acc += abi.meshParticleComputePush.particleCount;
    acc += abi.computePush.particleCount;
    acc += asuint(abi.clusterBoundsPush.invProj[0][0]);
    acc += asuint(abi.clusterBoundsPush.nearZ);
    acc += asuint(abi.clusterBoundsPush.farZ);
    acc += abi.forwardResolvePush.width;
    acc += asuint(abi.forwardResolvePush.roughnessCutoff);
    acc += abi.transparentNode.next;
    acc += asuint(abi.transparentNode.depth);
    acc += abi.transparentNode.meta;
    sink[0] = acc;
}
