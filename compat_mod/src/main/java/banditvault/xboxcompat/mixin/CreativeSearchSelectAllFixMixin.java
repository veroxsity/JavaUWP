package banditvault.xboxcompat.mixin;

import net.minecraft.class_342;
import org.spongepowered.asm.mixin.Mixin;
import org.spongepowered.asm.mixin.injection.At;
import org.spongepowered.asm.mixin.injection.Redirect;

/**
 * Clicking a slot in the creative inventory starts by selecting the whole
 * search query (setCursorToEnd(false) + setSelectionEnd(0)). On the Xbox Mesa
 * d3d12 stack the next frame submits RenderLayer.getGuiTextHighlight() for that
 * selection and the client dies with no Java exception and no crash log.
 *
 * Skipping only that trailing setSelectionEnd(0) leaves the caret collapsed at
 * the end of the query. Everything else is untouched: setCursorToEnd still
 * fires the responder that refreshes the filtered item list, and the search
 * tab stays open. require = 0 keeps other Minecraft versions on vanilla
 * behaviour if their CreativeInventoryScreen does not contain the call.
 */
@Mixin(net.minecraft.class_481.class)
public abstract class CreativeSearchSelectAllFixMixin {
    @Redirect(
        method = "method_2383(Lnet/minecraft/class_1735;IILnet/minecraft/class_1713;)V",
        at = @At(value = "INVOKE", target = "Lnet/minecraft/class_342;method_1884(I)V"),
        require = 0
    )
    private void banditvault$keepSearchSelectionCollapsed(class_342 field, int selectionEnd) {
        // Only the vanilla "select all" passes 0 here. Leave any other call alone.
        if (selectionEnd != 0) {
            field.method_1884(selectionEnd);
        }
    }
}
