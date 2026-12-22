// The registry can outlive a plugin instance. Equal stable IDs must not
// grant access to another client's live registrations, leases or sessions.
static void ClientIdentityChecks() {
    {
        Fixture f;
        UiClient alias{&f.registry,f.owner.id};
        auto peer=f.registry.Api(alias);
        auto layout=f.registry.LayoutApi(alias);
        auto preview=f.registry.LayoutSessionApi(alias);
        const auto record=f.registry.elements.at(firstId);
        const auto revision=f.registry.Revision();
        CHECK(peer.updateElement(peer.context,f.first,&record.desc)==MMS_E_ARGUMENT);
        CHECK(layout.setDefaultHints(layout.context,S(firstId),&record.defaultHints)==MMS_E_ARGUMENT);
        MmsUiLayoutSessionTargetInfoV1 info{Header<MmsUiLayoutSessionTargetInfoV1>(),919};
        CHECK(preview.queryTarget(preview.context,f.first,&info)==MMS_E_ARGUMENT && info.element==919);
        MmsHandle declined=1234;
        CHECK(f.registry.BeginLayoutPreview(alias,{Value(f.first,PreviewVisible)},declined)==MMS_E_ARGUMENT && declined==1234);
        CHECK(peer.unregisterItem(peer.context,f.first)==MMS_E_ARGUMENT);
        CHECK(f.registry.Revision()==revision && f.registry.elements.count(firstId));
    }
    {
        Fixture f;
        UiClient alias{&f.registry,f.owner.id};
        auto peer=f.registry.Api(alias);
        const auto destination=f.RegisterElement(alias,secondGroup,"mms.toolbar.main.extensions",MMS_UI_GROUP,nullptr);
        MmsHandle untouched=545;
        CHECK(f.registry.BeginLayoutPreview(f.owner,{Parent(f.first,destination)},untouched)==MMS_E_ARGUMENT && untouched==545);
        const auto preview=f.Begin({Value(f.second,PreviewVisible)});
        f.RegisterCommand(f.owner,"example.preview.idle");
        const auto command=f.registry.commands.at("example.preview.idle");
        CHECK(peer.updateCommand(peer.context,command->handle,&command->desc)==MMS_E_ARGUMENT);
        CHECK(peer.unregisterItem(peer.context,command->handle)==MMS_E_ARGUMENT);
        MmsPropertyDescV1 property{};property.info.h=Header<MmsPropertyDescV1>();
        property.info.id=S("example.preview.read");property.info.ownerPlugin=Text(f.owner.id);
        property.info.flags=MMS_PROPERTY_READ_ONLY;property.info.valueType=MMS_VALUE_UINT;
        property.read=[](void*,MmsObjectRef,MmsValue* value,MmsHandle* lease)->MmsResult {
            *value={};value->type=MMS_VALUE_UINT;value->value.unsignedValue=17;*lease=0;return MMS_OK;
        };
        property.releaseValue=[](void*,MmsHandle){};
        MmsHandle handle=0;
        CHECK(f.api.registerProperty(f.api.context,&property,&handle)==MMS_OK);
        CHECK(peer.updateProperty(peer.context,handle,&property)==MMS_E_ARGUMENT);
        CHECK(peer.unregisterItem(peer.context,handle)==MMS_E_ARGUMENT);
        MmsHandle tx=0;
        CHECK(f.api.beginLayout(f.api.context,f.registry.Revision(),&tx)==MMS_OK);
        f.registry.Retire(alias);
        CHECK(!f.registry.elements.count(secondGroup) && f.registry.elements.count(firstId) && f.registry.elements.count(groupId));
        CHECK(f.registry.commands.count("example.preview.idle") && f.registry.commands.count("example.preview.run"));
        CHECK(f.registry.properties.count("example.preview.read"));
        CHECK(f.api.commitLayout(f.api.context,tx)==MMS_E_STALE);
        CHECK(f.Info(preview).state==LayoutPreviewState::Active);
        CHECK(f.registry.EndLayoutPreview(f.owner,preview,f.Info(preview).revision,false)==MMS_OK);
        CHECK(f.registry.ReleaseLayoutPreview(f.owner,preview)==MMS_OK);
        CHECK(f.api.updateCommand(f.api.context,command->handle,&command->desc)==MMS_OK);
        CHECK(f.api.updateProperty(f.api.context,handle,&property)==MMS_OK);
        CHECK(f.api.unregisterItem(f.api.context,handle)==MMS_OK);
        f.registry.Retire(f.owner);
        CHECK(!f.registry.elements.count(firstId) && f.registry.elements.count("mms.toolbar.main.extensions"));
        CHECK(f.registry.elements.count("example.foreign.button") && !f.registry.commands.count("example.preview.run"));
    }
    {
        Fixture f;
        UiClient alias{&f.registry,f.owner.id};
        auto peer=f.registry.Api(alias);
        auto layout=f.registry.LayoutApi(alias);
        MmsUiSnapshotV1 snapshot{Header<MmsUiSnapshotV1>()};
        CHECK(f.api.acquireSnapshot(f.api.context,0,&snapshot)==MMS_OK);
        CHECK(f.registry.HasLeases(f.owner) && !f.registry.HasLeases(alias));
        peer.releaseSnapshot(peer.context,snapshot.handle);
        CHECK(f.registry.HasLeases(f.owner));
        f.api.releaseSnapshot(f.api.context,snapshot.handle);
        CHECK(!f.registry.HasLeases(f.owner));
        auto surfaces=f.registry.SurfaceApi(f.owner),other=f.registry.SurfaceApi(alias);
        MmsSpan anchors{};MmsHandle lease=0;
        CHECK(surfaces.acquireAnchors(surfaces.context,&anchors,&lease)==MMS_OK);
        other.releaseAnchors(other.context,lease);
        CHECK(f.registry.HasLeases(f.owner) && !f.registry.HasLeases(alias));
        surfaces.releaseAnchors(surfaces.context,lease);
        CHECK(!f.registry.HasLeases(f.owner));
        const auto record=f.registry.elements.at(firstId);
        MmsLayoutOpV1 op{Header<MmsLayoutOpV1>()};
        op.elementId=S(firstId);op.operation=MMS_LAYOUT_VISIBLE;op.expectedGeneration=record.desc.generation;
        MmsHandle tx=0;
        CHECK(f.api.beginLayout(f.api.context,f.registry.Revision(),&tx)==MMS_OK);
        CHECK(peer.applyLayout(peer.context,tx,&op)==MMS_E_NOT_FOUND);
        CHECK(layout.stageHints(layout.context,tx,op.elementId,op.expectedGeneration,&record.defaultHints)==MMS_E_NOT_FOUND);
        CHECK(peer.commitLayout(peer.context,tx)==MMS_E_NOT_FOUND);
        peer.cancelLayout(peer.context,tx);
        CHECK(f.api.applyLayout(f.api.context,tx,&op)==MMS_OK && f.api.commitLayout(f.api.context,tx)==MMS_OK);
        CHECK(!f.Effective().visible);
    }
    {
        Fixture f;
        MmsHandle tx=0;
        CHECK(f.api.beginLayout(f.api.context,f.registry.Revision(),&tx)==MMS_OK);
        MmsLayoutOpV1 op{Header<MmsLayoutOpV1>()};
        op.operation=MMS_LAYOUT_CREATE_GROUP;op.elementId=S(secondGroup);
        op.parentId=S("mms.toolbar.main.extensions");op.value.groupLabel=S("Saved group");
        CHECK(f.api.applyLayout(f.api.context,tx,&op)==MMS_OK && f.api.commitLayout(f.api.context,tx)==MMS_OK);
        const auto group=f.registry.elements.at(secondGroup);
        CHECK(group.layoutGroup && f.api.unregisterItem(f.api.context,group.handle)!=MMS_OK);
        f.registry.Retire(f.owner);
        CHECK(f.registry.elements.count(secondGroup));
        UiClient reload{&f.registry,f.owner.id};
        auto ui=f.registry.Api(reload);
        CHECK(ui.beginLayout(ui.context,f.registry.Revision(),&tx)==MMS_OK);
        op.operation=MMS_LAYOUT_REMOVE_GROUP;op.expectedGeneration=group.desc.generation;
        CHECK(ui.applyLayout(ui.context,tx,&op)==MMS_OK && ui.commitLayout(ui.context,tx)==MMS_OK);
        CHECK(!f.registry.elements.count(secondGroup));
    }
    std::puts("UI client identity: registrations, previews, transactions, leases, persistent groups");
}
