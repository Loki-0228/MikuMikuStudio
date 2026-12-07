    // The scene walks use the first intercepted indexed draw of each carrier.
    // The first ordinary object draw starts the preprocess walk. The repeat
    // boundary clears the earlier shadow-map records before each geometry turn.
    enum class CarrierPhase : unsigned {
        ZPlotAccessory, ZPlotModel,
        EarlyAccessory, ProjectedAccessory, ProjectedModel,
        OpaqueModel, TransparentModel, ModelOutline, LateAccessory, End
    };
    using CarrierDrawOrder = std::tuple<CarrierPhase, unsigned, size_t>;
    struct CarrierDrawRecord {
        CarrierDrawOrder order{CarrierPhase::End, 0, 0};
        size_t draw = SIZE_MAX;
        uint32_t mode = MMS_DX12_GEOMETRY_OBJECT;
    };
    struct CarrierTurnRecords {
        std::array<CarrierDrawRecord, kModelSlotCount + 255> objects{};
        CarrierDrawRecord firstTracked;
        CarrierDrawOrder firstStandardDraw{CarrierPhase::End, 0, 0};
        size_t firstStandardIndex = SIZE_MAX;

        void Visit(const Draw& draw, size_t index, const CarrierDrawOrder& order, uint32_t mode) {
            if (!draw.carrierOnly) {
                if (order < firstStandardDraw) {
                    firstStandardDraw = order;
                    firstStandardIndex = index;
                }
                return;
            }
            auto& record = objects[(draw.accessory ? kModelSlotCount : 0) + draw.modelSlot];
            if (order < record.order) record = {order, index, mode};
        }
    };
    CarrierTurnRecords carrierRecords;
    MmsDx12MmeLightCaptureV1 mmeLightCapture{};

    void CaptureCarrierDrawRecords(MMDApp& app, bool shadowMap) {
        carrierRecords = {};
        const auto shader = UseEffectModelRenderer(&app);
        const bool projected = GroundProjectionEnabled(app);
        const bool hasCarrier = std::any_of(draws.begin(), draws.end(), [](const Draw& draw) { return draw.carrierOnly; });
        for (size_t i = 0; i < draws.size(); ++i) {
            const auto& draw = draws[i];
            if (!draw.count) continue;
            auto& instance = mmeObjectModulation[(draw.accessory ? kModelSlotCount : 0) + draw.modelSlot];
            if (hasCarrier && !instance.vertexCountCaptured && (!draw.carrierOnly || (shader && draw.zplotCaster))) {
                instance.sceneCounts.vertexCount = draw.counts.vertexCount;
                instance.vertexCountCaptured = true;
            }
            const auto capture = [&](const CarrierDrawOrder& key, uint32_t mode) {
                if (key < carrierRecords.firstTracked.order) carrierRecords.firstTracked = {key, i, mode};
            };
            if (shader && shadowMap && draw.zplotCaster) {
                capture({draw.accessory ? CarrierPhase::ZPlotAccessory : CarrierPhase::ZPlotModel, draw.modelSlot, i},
                    MMS_DX12_GEOMETRY_ZPLOT);
            }
            const auto visit = [&](CarrierPhase phase, unsigned order, uint32_t mode) {
                const CarrierDrawOrder key{phase, order, i};
                if (draw.accessory || !shader || !app.ModelNonDisplayMode()) capture(key, mode);
                if (hasCarrier) carrierRecords.Visit(draw, i, key, mode);
            };
            if (projected && draw.castsGroundShadow)
                visit(draw.accessory ? CarrierPhase::ProjectedAccessory : CarrierPhase::ProjectedModel,
                      draw.accessory ? draw.modelSlot : 0, MMS_DX12_GEOMETRY_SHADOW);
            if (draw.accessory || draw.materialAmbient[3] > 0.f) {
                if (draw.accessory) {
                    const bool early = int(draw.accessoryOrder) < app.AccessoryRenderSplitOrder();
                    visit(early ? CarrierPhase::EarlyAccessory : CarrierPhase::LateAccessory,
                          draw.accessoryOrder, BodyEffectMode(draw, shader));
                } else {
                    visit(draw.alpha ? CarrierPhase::TransparentModel : CarrierPhase::OpaqueModel,
                          0, BodyEffectMode(draw, shader));
                }
            }
            if (!draw.accessory && draw.edge) visit(CarrierPhase::ModelOutline, 0, MMS_DX12_GEOMETRY_EDGE);
        }
        // Scene techniques can bind while an ordinary object's stream is active.
        // Its size/stride is cached on the carrier independently of its replayable draw.
        if (!hasCarrier) return;
        for (size_t i = 0; i < carrierRecords.objects.size(); ++i) {
            const auto& record = carrierRecords.objects[i];
            auto& instance = mmeObjectModulation[i];
            if (instance.vertexCountCaptured || record.draw == SIZE_MAX) continue;
            const size_t source = record.order < carrierRecords.firstStandardDraw
                ? record.draw : carrierRecords.firstStandardIndex;
            if (source != SIZE_MAX) {
                instance.sceneCounts.vertexCount = draws[source].counts.vertexCount;
                instance.vertexCountCaptured = true;
            }
        }
    }

    void CaptureMmeLight(MMDApp& app, const Frame& frame, const float beginWorld[16], const D3DMATRIX& view) {
        const auto& record = carrierRecords.firstTracked;
        if (record.draw == SIZE_MAX) return;
        const auto& draw = draws[record.draw];
        using Matrix = d3dx::D3DXMATRIXF;
        Matrix combined;
        std::memcpy(&combined, frame.fittedShadowMatrix.data(), sizeof(combined));
        if (draw.accessory && (record.mode == MMS_DX12_GEOMETRY_OBJECT_SS || record.mode == MMS_DX12_GEOMETRY_ZPLOT)) {
            Matrix placement{}, local{};
            const auto* accessory = app.AccessorySlot(draw.modelSlot);
            if (!accessory) return;
            EffectAccessoryWorldMatrix(app, *accessory, &placement.m[0][0]);
            auto& api = d3dx::Get();
            api.multiply(&local, &placement, &combined);
            if (record.mode == MMS_DX12_GEOMETRY_ZPLOT) {
                Matrix inverse{};
                if (!api.inverse(&inverse, nullptr, &placement)) return;
                api.multiply(&combined, &inverse, &local);
            } else {
                combined = local;
            }
        }
        std::memcpy(mmeLightCapture.base.values, &combined, sizeof(combined));
        std::copy_n(beginWorld, 16, mmeLightCapture.beginWorld);
        std::memcpy(mmeLightCapture.cameraView, &view, sizeof(view));
        std::copy_n(&frameLight.Direction.x, 3, mmeLightCapture.lightDirection);
        mmeLightCapture.base.flags = MMS_DX12_OBJECT_MATRIX;
    }
