// Fixture for test_73_type_hierarchy.sh (plan.md §6.53).
class thy_item; endclass
class thy_base #(type T = int);
endclass
interface class thy_if; endclass
class thy_mid extends thy_base #(thy_item) implements thy_if;
endclass
class thy_leaf1 extends thy_mid; endclass
class thy_leaf2 extends thy_mid; endclass
