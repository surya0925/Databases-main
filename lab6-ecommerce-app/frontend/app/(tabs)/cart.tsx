import React, { useCallback, useState } from 'react';
import { View, Text, KeyboardAvoidingView, Platform, ListRenderItemInfo, Alert, ActivityIndicator, StyleSheet, FlatList } from 'react-native';
import { SafeAreaView } from 'react-native-safe-area-context';
import { useFocusEffect, useRouter } from 'expo-router';
import CartItem ,{CartItemData} from '../../components/CartItem';
import { apiCall } from '../../utils/api';
// TODO: Define CartItemData interface

export default function Cart() {
    // TODO: Define state variables (cartItems, totalPrice, loading)
    const router = useRouter();
    const [cartItems, setCartItems] = useState<CartItemData[]>([]);
    const [loading, setLoading] = useState(true);
    const [totalPrice, setTotalPrice] = useState(0);

    useFocusEffect(
        useCallback(() => {
            fetchCart();
        }, [])
    );

    const fetchCart = async () => {
        // TODO: Implement fetchCart logic
        // Hint: You'll need to use the apiCall utility and set state
        setLoading(true);
        try {
            
            const cartData = await apiCall('/display-cart');
            setCartItems(cartData.cart || []);
            setTotalPrice(cartData.totalPrice);
        } catch (error) {
            console.error(error);   
        }finally {
            setLoading(false);
        }
    };

    // Function to handle quantity updates
    const handleUpdateQuantity = async (productId: string | number, newQuantity: number) => {
        // TODO: Implement handleUpdateQuantity logic
        // Hint: This involves calling the API and updating local state
        try {
            if (newQuantity === 0) {
                await apiCall('/remove-from-cart', {
                    method: 'POST',
                    body: { product_id: productId },
                    silent: true
                });
            } else {
                await apiCall('/add-to-cart', {
                    method: 'POST',
                    body: { product_id: productId, quantity: newQuantity },
                    silent: true
                });
            }

            await fetchCart();
        
        } catch (error: any) {
            console.error(error);
            Alert.alert('Error', error.message || 'Failed to update cart');
        }
    };

    const renderItem = ({ item }: ListRenderItemInfo<any>) => (
        <CartItem item={item} onUpdateQuantity={handleUpdateQuantity} />
    );

    //
    if (loading) {
        return (
            <View style={styles.center}>
                <ActivityIndicator size="large" color="#007AFF" />
            </View>
        );
    }
    return (
        <SafeAreaView style={{ flex: 1 }} edges={['top', 'left', 'right']}>
            <KeyboardAvoidingView
                style={{ flex: 1 }}
                behavior={Platform.OS === 'ios' ? 'padding' : undefined}
            >
                <Text style={styles.title}>My Cart</Text>

                {/* 
                   TODO: Implement the Cart UI 
                   - Handle empty cart state
                   - Render list of items if cart is not empty
                   - Render footer with total price and checkout button
                */}
                <View style={{ flex: 1 }}>
                    {cartItems.length === 0 ? (
                        <Text style={{ padding: 20 }}>Your cart is empty</Text>
                    ) : (
                        <>
                            <FlatList
                                data={cartItems}
                                keyExtractor={(item) => item.product_id.toString()}
                                renderItem={renderItem}
                                extraData={cartItems}
                                contentContainerStyle={{ padding: 20 }}
                                style={{ flex: 1 }}
                            />

                            <View style={styles.footer}>
                                <Text style={styles.totalText}>
                                    Total: ₹{totalPrice}
                                </Text>

                                <Text
                                    style={styles.checkoutButton}
                                    onPress={() => router.push('/checkout')}
                                >
                                    Checkout
                                </Text>
                            </View>
                        </>
                    )}
                </View>
                
            </KeyboardAvoidingView>
        </SafeAreaView>
    );
}

// TODO: Define styles
const styles = StyleSheet.create({
    container: {
        flex: 1,
        backgroundColor: '#f5f5f5',
    },
    title: {
        fontSize: 28,
        fontWeight: 'bold',
        paddingHorizontal: 20,
        paddingTop: 20,
        paddingBottom: 10,
    },
    searchContainer: {
        paddingHorizontal: 20,
        paddingBottom: 10,
    },
    searchInput: {
        backgroundColor: '#fff',
        padding: 12,
        borderRadius: 10,
        borderWidth: 1,
        borderColor: '#e0e0e0',
        fontSize: 16,
    },
    center: {
        flex: 1,
        justifyContent: 'center',
        alignItems: 'center',
    },
    list: {
        padding: 15,
        paddingBottom: 100,
    },
    footer: {
        marginTop: 20,
        padding: 15,
        borderTopWidth: 1,
        borderColor: '#ccc'
    },

    totalText: {
        fontSize: 18,
        fontWeight: 'bold',
        marginBottom: 10
    },

    checkoutButton: {
        backgroundColor: '#007AFF',
        color: 'white',
        textAlign: 'center',
        padding: 12,
        borderRadius: 6,
        fontWeight: 'bold'
    }
});